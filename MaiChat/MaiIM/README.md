# MaiIM SDK

Studio 的账号登录、设备授权和 UI 归宿主。此库处理消息创建、地址校验、附件步骤、异步请求关联、防止错误签名链接、设备名录、投递去重和确认。使用 C++17 标准库，编译时引用仓库固定版本的 nlohmann/json，消费端只需要 MaiIM.h、静态库和平台 C++ 运行库。

## 公共接口与线路

- 通用发送入口为 [MessageManager](../IM/IMessageManager.h)，数据类型见 [Message.h](../IM/Message.h) 和 [Conversation.h](../IM/Conversation.h)。GroupManager 支持建群、群列表和成员列表。自建群允许群主移除其他成员，非群主可退群。群消息的发送者可以调用 GetGroupMessageReaders 区分原收件人中仍在群内的已读和未读成员。ConversationManager 查询会话页与总未读。历史、已读与回执查询由 MessageManager 提供。操作 ID 与远端 ID 分开，ACK 只抑制当前登录的重投。
- Qt 的 [RemoteIMClient](../desktop/src/im/RemoteIMClient.h) 及 iOS 的 [RemoteIMClient](../ios/MaiChat/MaiChat/IM/RemoteIMClient.swift) 承担各平台现有抽象。[SessionTransport](../IM/SessionTransport.h) 与 [IMSessionProvider](../ios/MaiChat/MaiChat/IM/IMSessionProvider.swift) 面向创作中心和连接器。公共层及实现边界见 [IM](../IM/README.md)。
- 进程第一次调用 maiim_chat_startup_route 时锁定普通聊天实现，之后修改偏好需完全退出并重启。默认腾讯。工作站授权和同账号 Session 不使用该偏好。

[客户端类图](../../docs/design/maiim-client-classes.svg)中，应用装配时选择一个发送器。普通好友和群聊默认腾讯。调用方在创建时只提供内容，在发送时选择收件人。工作站协议和普通聊天各自检查消息类型。

```cpp
// The adapter is injected at login. Use the existing outbox row ID on retry.
MaiIM::MessageManager messages(adapter);
auto message = messages.CreateTextMessage("hello");
message.clientID = rowID;
messages.SendMessage(message, recipientID, {}, callbacks);
```

- [Message.h](../IM/Message.h) 定义草稿、投递收据、错误和回调。[IMessageManager.h](../IM/IMessageManager.h) 校验单聊和群聊地址互斥，确保同一次发送最多报告一个终态。回调在适配器完成线程上执行。
- [MaiIMChat.h](MaiIMChat.h) 的 ChatTransport 接受登录作用域内的 POST 函数，好友和群聊均支持文字和引用。UTF-8 自定义消息仅用于单聊。传入 ChatTransfer 及摘要和字节数后支持图片、文件、语音和视频。单个对象最大 20 MiB。宿主负责校验传输前后的字节摘要。网络结果不确定时保留原操作 ID。
- [MaiIMStudioClient.h](MaiIMStudioClient.h) 的 Client 负责工作站授权、收件、附件和确认。旧的三参数 CreateTextMessage 仍兼容，新代码使用 CreateSessionTextMessage 明示用途。
- [MaiIMC.h](MaiIMC.h) 提供 C ABI，maiim_chat_create 只生成普通发送请求体，由宿主发送给同一账号消息服务。静态库分发时按引用顺序合并成单个 MaiIM.h，仓库内源码按职责拆分。独立的原生会话组件 [SessionClient.h](SessionClient.h) 通过 SessionTransport 承接创作中心和连接器，未随工作站静态库打包。
- FriendshipManager 使用宿主登录范围内的 AccountRequest 调用账号服务的 /v1/friends 系列接口。AddFriend 和 DeleteFriend 使用账号，GetFriendList 返回账号及 IM ID。GetFriendApplicationList 只返回待处理的来信。DecideApplication 使用这一轮的 requestID，旧申请不能批准新申请。C++ 宿主需要与新版头文件一起重新编译。
- 群媒体和引用需要相应的消息服务和客户端。SDK 的收发及查询能力独立于各端当前的群聊控件。已有仅支持群文字的版本不能直接展示群媒体。
- 目前没有等价实现腾讯的全部好友、群管理、漫游、未读、推送和媒体接口。自研聊天仍依赖原有联系人、群目录和登录流程。自定义消息承载的是应用数据，不能凭好友关系授权执行。

## 在不链接腾讯 SDK 的环境验证

MaiIM::ChatClient 实现 IM::IIMClient。宿主为每次登录提供独立的账号请求、消息请求、发送器与事件注册表。Session 扩展可通过工厂注入。桌面自研线路也通过这个入口访问好友、群、消息和会话。

- Poll 接收一页待投递消息。保存完成后调用 SettleDelivery，失败时传 false 请求延迟重投。成功入库与用户阅读分开处理。只在首次落库后发布事件。
- FindMessages 按调用顺序返回本账号能访问的消息，最多 100 个 ID。GetGroupsInfo 仅返回已加入的群。ClearHistory 的操作 ID 在重试时必须保持不变。
- GetBlackList 和 SetBlocked 通过消息服务管理当前账号的屏蔽名单。GetUserStatus 只返回可见好友的自研线路状态。未返回的 ID 应显示未知。
- C++ 接口和虚函数有变更，使用方须与新版头文件同编。服务接口升级前请保留现有默认线路。

在已准备好 services/auth 测试依赖的仓库根目录执行下列命令。测试使用临时 SQLite 数据库与合成账号，媒体对象由本地测试程序提供。

```sh
cmake -S MaiChat/MaiIM -B build/maiim -DMAIIM_TEST_ACCOUNT_SERVICE=ON
cmake --build build/maiim --config Release
ctest --test-dir build/maiim -C Release --output-on-failure
```

该测试覆盖 SDK 和消息服务。平台登录、手机推送和各端界面需另行验收。

## 构建

SDK 与 MaiChat 桌面版共用 [VERSION](../VERSION)，只在该文件维护三段数字版本。源码包须保留同级的 `MaiChat/IM` 公共头文件目录，以及 `MaiChat/VERSION` 及 `MaiChat/MaiChatVersion.cmake`。SDK ABI、传输协议及移动端应用版本独立管理。Android 构建会检查 SDK 与宿主的 VERSION 完全一致。

从主仓库根目录执行当前系统对应的命令。

```sh
python3 MaiChat/MaiIM/build-sdk.py --target darwin-arm64
python MaiChat/MaiIM/build-sdk.py --target win32-x64
```

需 Python 3、CMake 3.22 或更高版本。Mac 使用 Apple Clang 和 libc++，部署目标为 macOS 11.0。Windows 使用 Visual Studio 的 x64 MSVC Release 动态 CRT。脚本先跑本机 CTest，再安装到 `.cache/maiim-sdk/<target>/`。跨仓消费者只编译自己的桥，链接 `manifest.json` 中指定的库。核对目标、ABI 1 和 sha256 各项，随包保留两份许可证。不要将平台账号凭据放进包或日志。

## 随 MaiChat 发布

[发布流程](../../docs/releases/README.md)要求两个平台使用同一标签和源码提交。消费端指定标签和平台，从 `https://github.com/wanhongqing123/MaiChat/releases/download/<标签>/` 下载 `MaiIM-SDK-<去掉前导 v 的版本>-<平台>.zip` 和同名 `.zip.sha256`。先核对外层校验文件，再按白名单解压。包内 `manifest.json` 的 `version` 与 MaiChat 桌面版本一致，预发布后缀仅保留在标签和资产名中。`release_tag` 和 `commit` 标识宿主版本和完整提交。核对目标平台、ABI、文件名和四项内容哈希后再缓存或链接。两份许可证随包保留。

## 调用约定

- 每个已认证身份创建一个实例。工作站传入 `{device,self,human,peers,expires}`。device 是安装 ID，其他字段来自 claim 的 im。手机和 MaiChat 桌面代表主账号，device 为 owner，self 等于 human。peers 仅含已授权同通道的安装 ID 到 IM ID 映射。expires 为 Unix 毫秒。切换账号时停止回调并销毁实例。仅隔离测试可设置非零 loopback_port。
- 工作站 v1 帧必须包含字符串 `text`。仅当本人从 `owner/inbox` 向工作站非目录会话发送带有效附件的 `input` 时，允许明确传入 `""`。有配文时原样保留，纯空白、字段缺失或非字符串均拒绝。接收端须支持此约定。
- C++ 通过 `MaiIM::Client` 的 CreateCustomMessage 或 CreateFileMessage 传入原 v1 帧及可选附件描述的 JSON，SendMessage 返回 Step。Poll、Ack、GetDeviceList、DownloadFile 同样返回 Step。AddAdvancedMsgListener 接收原始投递，取消监听用 RemoveAdvancedMsgListener。回调发生在完成 Poll 的线程。不要在回调期间释放正在调用的实例。
- C 接口使用 maiim_create、maiim_call、maiim_free、maiim_destroy。所有输入是 UTF-8 JSON，每个返回字符串由调用者释放。create 操作输入 frame 和可选 attachment，结果中 message 交给 send。poll、roster 无其他参数，ack 带 ids，download 带 poll 返回的完整 message。
- 处理 Step 时，若有 request，按 method 发起请求。POST 将 path 拼接至同源的 /v1/auth/studio/maiim/ 下，传 body 和当前账号或安装的 Bearer。PUT 和 GET 只使用 SDK 核对后的 url 和 headers，不发送账号凭证，禁用重定向。PUT 发本地原文件，GET 写入私有临时文件，核对长度后才对用户可见。
- 每次 HTTP 完成调用 Complete 或发送 `{op:"complete",ticket,status,body,size}`。POST 的 body 是 JSON 对象，文件步骤用实际字节数 size，网络错误传 status 0。每个 ticket 只结算一次，每实例至多 128 个在途操作。继续处理下一步 request，直到 ok 为 false 或得到 result。
- send 的服务端接受、ack 的本地接收确认、业务 receipt 和 result 各自独立。断线后继续 poll，重发保留原 frame.id。接收端完成本地处理后才对该安装 ack，未确认的消息可能重投。若 needs_roster 为真，先处理本页已校验消息，再刷新名录并重拉。不要因未知来源确认整批。例见 tests/DeliveryTest.cpp。

## 同账号路由和收件

保持 C ABI 1。普通聊天与群消息仍由已有适配器发送。Qt 和 Swift 用 `maiim_resolve_route` 判定已授权的目标，未知通道返回 `MaiIMUnsupported`。只有明确收到旧服务名录时才允许省略 transport。超时和其他发送失败不能触发换路。

Studio 的新版名录带 `delivery_version:2` 和每个安装的 `grant_id`。构造客户端时传同通道的 `peers`、`grants` 字典，工作站另传本机 `grant_id`。主账号设置 `sync_inputs:true` 后可获得其他已登录端发起的 `projection:true` 副本。按 `frame.to` 和 `frame.id` 合并为已发消息，不向执行入口转交。接收结果按 `replyTo` 关联这条输入。跨授权重建实例并隔离待处理记录。

```cpp
// deviceID, roomID and grantID come from the authenticated directory.
MaiIM::SessionRoute route{{deviceID, roomID, grantID}, {}};
auto message = client.CreateSessionTextMessage(route, text, requestID);
if (message) drive(client.SendMessage(message));
```

C 接口的 create 可传 `sessionRoute.to={device,session,epoch}`、`id`、`text` 和可选的 `attachment`。Studio v1 使用安装授权代次，源为工作站时还需传 `sessionRoute.source_session`。原生 Session 仍由 MaiSessionReplica 以目录里的登录、会话和 session_epoch 校验，不能互换两种代次。

- Poll 的扫描位置由 SDK 持有。宿主按 more 继续拉取，不能用最后处理的位置代替 ACK。原始监听和返回数组只选一个入口写入。
- 已持久提交的项用 Ack 确认。临时失败项调用 `Defer(ids,3000)`，对应 `{"op":"defer","ids":["delivery-id"],"delay_ms":3000}`，只影响本接收者。旧服务不支持时保持未确认。
- 同一附件操作必须沿用原始消息 ID 和内容。新服务若已受理会直接返回原收据。仅 PUT 完成但提交结果不明时，不要凭进度重新创建发送任务。SDK 不持久化本机凭据或文件路径。

## 原生创作中心和连接器

麦作客户端使用 `SessionClient.cmake` 中的 `MaiIM::Sessions`。C++ 入口为 `SessionClient.h` 的 `MaiIM::SessionClient::request`，C 入口为 `maiimSessionRequest`。两者使用相同的请求 ID、操作和 JSON 正文。SDK 统一完成封包和会话目录分页，授权与业务回执保持独立。连接、传输选择、按安装收件、版本确认和时间线都在本目录内。好友消息绑定到本地 Agent 的业务规则仍由 SessionIM 处理。

独立分发的五件 SDK ZIP 供 MaiStudio 链接工作站接口。使用原生会话组件的宿主另外编译 SDK 的 Sessions 目标并提供现有的网络、TLS、SQLite 和线程依赖。两者均使用 MaiChat/VERSION，不能从工作站 ZIP 推断其中含原生会话组件或腾讯全量接口。

## 普通聊天和工作站的增量接口

- ChatClient 的 Connect 使用宿主当前账号的授权，检查响应中的用户身份。Disconnect 仅移除当前登录的在线标记。重连不切换 IM 提供者。
- FriendshipManager 的 WatchProfiles 按游标读取可见好友状态和头像，SetSelfAvatar 提交已有头像上传流程的稳定地址。
- GroupManager 支持 InviteGroupMember、MuteGroupMember 和 DismissGroup。MessageManager 支持 RevokeMessage。收到 recalled 后用原 ID 替换本地记录，再确认新的投递票据。
- ConversationManager 的 SetPreferences 支持单独更新置顶或免打扰，GetPreferences 读取账号设置。
- 工作站公开步骤的解析、分片归并与展示由应用层 SessionIM/MaiStudioConversation 负责。SDK 只投递消息。
