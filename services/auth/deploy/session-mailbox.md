# Session 临时投递与可选的 Apple 通知

## 投递范围

查看设备在首次打开房间后协商 `maiim_mailbox=1`，后续仅对该账号、设备槽位、安装标识和房间代次暂存。设备已有的聊天记录仍在本机。服务端将已发布的完整用户和助手消息、删除标记与发布事务一同写入 SQLite。相同消息 ID 的后续修订覆盖前一版并更换收据。执行中的增量、输入操作、审批和停止不进入待投递队列。

暂存最多 7 天，订阅绑定在 28 天没有续订后清除。设备每页接收至多 20 个条目，成功写入本地后提交本页准确的收据。旧收据无法删除同 ID 的新版本。通知送达不删除消息。数据库与 WAL 可能在确认前含有消息正文，应限制文件权限、备份范围及保留时间。账号清理工具已覆盖新增表。

先备份 Session 数据库，再更新转发服务，最后更新客户端。使用集群授权模式时，协调服务和所有候选节点的表结构签名需要同步升级。升级会改变签名，不能混用旧协调服务。单机或同一协调库的部署能在宿主离线时补收。未覆盖独立数据库之间的离线队列迁移。未成功提交到服务端、从未订阅或超期的消息无法承诺恢复。

## 可选 APNs

目前接入单机 Session 服务。已有的前台及后台本地提醒不依赖 APNs。测试推送实际送达需要已启用 Push Notifications 的 App ID、匹配的签名描述文件和服务端 APNs 密钥。参见 [Apple 应用注册说明](https://developer.apple.com/documentation/usernotifications/registering-your-app-with-apns) 和 [服务端发送说明](https://developer.apple.com/documentation/usernotifications/sending-notification-requests-to-apns)。

| 环境 | MaiChat 目标的 Swift 编译条件 | MAICHAT_APNS_ENVIRONMENT | 服务端 MAIIM_APNS_ENV |
| --- | --- | --- | --- |
| 开发 | MAICHAT_SESSION_APNS | development | sandbox |
| 分发 | MAICHAT_SESSION_APNS 和 MAICHAT_APNS_PRODUCTION | production | production |

在 MaiChat 应用目标设置 `MAICHAT_SESSION_ENTITLEMENTS=SessionPush.entitlements`。使用团队的签名配置，检查产物的 aps-environment。非推送构建保持默认值。服务端设置 MAIIM_APNS_TEAM、MAIIM_APNS_KEY_ID、MAIIM_APNS_ENV 和 MAIIM_APNS_KEY_FILE。最后一项只填写运行账号可读的密钥文件路径，推荐用 systemd LoadCredential 提供。不得将密钥内容、设备令牌写入仓库或日志。四项全部省略时推送关闭。

客户端通过已认证的 presence 登记推送。令牌和授权可晚于首次连接。等待系统查询或令牌时省略 session_push，授权被拒或开启免打扰时发送 enabled=false。有效登记变更会唤醒现有收件轮询，断线时由重连使用最新状态。服务端等待约 3 秒以允许本机确认，合并通知，不传消息正文。相同登记保留失败退避时间，换令牌或重新登录时重置，旧请求的响应不能取消新登记或清掉待提醒标记。

验证前台已读不提醒、后台能本地收取时不重复推送、系统挂起时收到通用提醒，以及重新上线后确认清除。冷启动和后台恢复都应只消费一次通知点击，会话摘要打开创作中心，普通 MaiIM 聊天摘要打开消息列表。普通聊天需另行启用 MaiIM 聊天与客户端 chat 登记。无网络、系统限制或用户关闭通知时，应用重新连接仍使用队列补收。Android 未接入额外厂商 SDK。

### 通知定位

APNs 摘要与 iOS 本地提醒通过 maiim_room 定位，值等于登录后当前会话目录的 notification_route。只有账号、宿主槽位、宿主登录、会话和代次都匹配才能打开。该值不能用于鉴权，不写入分析日志。不同会话使用各自的折叠标识，同一会话连续消息可合并。每台设备每次调度按最早待提醒的房间处理，成功后只取消该房间已经覆盖的提醒，投递收据仍由收件端落库后确认。

升级时将 session-sync-service.js 的目录字段、maiim-mailbox.js 的房间标识和 maiim-push.js 的分组合并逻辑一起部署，再更新手机。验证时应选择与上次打开不同的远端会话，覆盖冷启动、切换账号、同名会话及已关闭会话。不使用缺少对应目录标识的空通知验证会话定位。

### MaiStudio 的 iOS 通知

默认 MaiIM 工作站以 `MAICHAT_STUDIO_ENABLED=1` 启动。在消息进程一起部署 `session-sync-server.js`、`studio-maiim.js`、`maiim-push.js`、`maiim-studio-push.js`。沿用同账号 APNs 配置，普通聊天是否切换 MaiIM 不影响工作站。显式选择腾讯的旧工作站不走此路径。

支持定位的 iOS 在已有的 `session_push` 中设置 `studio: true`。不支持该字段的旧客户端不接收工作站通知。工作站只对发往主账号的结果、错误、附件、审批和提问申请提醒。目录、回执、执行状态和长文本分片不提醒。服务保留原始投递行，用每个登录实例独立的落库确认和推送标记去重。推送成功不代表对话已读。

通知包含 `maiim_studio` 和 `maiim_room`。后者是按顺序用单个 NUL 分隔 studio-v1、公开账号 ID、工作站安装 ID、当前授权代次、会话 ID 后计算的 UTF-8 SHA-256 小写十六进制值。不得传递消息内容或原始标识。手机切到消息页后，在当前账号的有效授权及已收会话中查找，最长等待 15 秒。授权已换、目录中已删除或超时时保留列表，不回退到最近会话。

本地执行 `node --test studio-push.test.js session-sync-websocket.test.js` 验证投递。iOS 模拟器的 `MySettingsUITests/testStudioSystemBanner` 需为 xcodebuild 设置 `TEST_RUNNER_MAICHAT_STUDIO_PUSH_TEST=1`。待输出 `READY_FOR_STUDIO_BANNER`，在同一测试模拟器执行以下命令。使用合成账号的定位值，无需实际 APNs 凭据。

```sh
printf '%s' '{"aps":{"alert":{"title":"MaiStudio","body":"工作站会话有新消息"},"sound":"default"},"maiim_studio":true,"maiim_room":"ede71f2f2c491762893b498245b585a89abdb4de03a2399f36f828e4e5bca028"}' | xcrun simctl push "$SIMULATOR_UDID" com.kongshang.maichat -
```

### 工作站目录和离线投递

同账号的创作中心和连接器共用持久化的 sync_sessions。工作站有自己的授权和目录，每台设备上线或目录变化时，消息服务请求一次只读列表。只在当前授权和请求匹配的 end 到达后整份发布，半份目录不覆盖前一版。目录只含展示与定位信息，不能作为执行授权。服务端收到新的有效会话列表后才撤下删除项。

支持此功能的手机通过 presence 声明 studio_catalog=1，工作站目录通过同一会话连接按设备版本更新。复用已有 QUIC 优先、TLS 与 WSS 回退，不开放新端口。HTTP 的 auth/studio/maiim/directory 供冷启动和手动回读，只有当前主账号可用。新启用的设备至少上线一次才有服务器快照。只覆盖原生 MaiIM 工作站。

手机只有在已取得服务器目录并且工作站授权不可用时才调用 auth/studio/maiim/enqueue。文字最多保留 24 小时，附件受现有私有对象 1 小时有效期限制，最多 128 条待发。不得把普通已发送的旧授权请求重绑到新授权。新授权完整列出原房间后，服务端只把显式待发的消息一次性绑定给同账号、同安装、同 IM 身份的该会话。已删除或不匹配的目标不执行。补发仍走原有持久化和收据，排队成功不等于执行完成。

单机部署同步更新 studio-directory.js、studio-maiim.js、session-sync-service.js、session-sync-server.js、purge-session-sync-account.js。旧服务回退前需要检查待发消息，保留现有数据库，避免已经投递的任务重复执行。旧版清理程序没有覆盖新增表，删除账号时须使用新版工具。

## MaiIM 通信排障

部署消息服务时须同时带上 `maiim-diagnostics.js`。保留服务进程的标准错误输出并在部署端设置轮换。按 `component=maiim.server` 过滤单行 JSON，时间为 Unix 毫秒。成功的快速空轮询默认省略。通过 `frame` 关联相同操作，通过 `request` 区分原生工作站的每次请求。排查推送时用 `notice` 查 APNs 的 `items`。详见[排障记录](../../../docs/diagnostics/2026-12-29-maiim-delivery-logs.md)。
