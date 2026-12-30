# MaiIM SDK

Studio 的账号登录、设备授权和 UI 归宿主。此库处理消息创建、地址校验、附件步骤、异步请求关联、防止错误签名链接、设备名录、投递去重和确认。独立 SDK 通过一个头文件和一个静态库提供 C ABI、C++17 接口及原生会话传输。消费端还需链接平台运行库与下文列出的系统库。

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
- [MaiIMChat.h](MaiIMChat.h) 的 ChatTransport 接受登录作用域内的 POST 函数，好友和群聊均支持文字和引用。UTF-8 自定义消息仅用于单聊。传入 ChatTransfer 及摘要和字节数后支持图片、文件、语音和视频。单件图片、语音上限为 28 MB，文件、短视频上限为 100 MB（按 1 MB = 1,048,576 字节校验，包含边界）。工作站保留 studio-voice-秒数s.m4a 语音命名。消息只带受控引用，原件独立传输。宿主负责校验传输前后的字节摘要。网络结果不确定时保留原操作 ID。
- [MaiIMStudioClient.h](MaiIMStudioClient.h) 的 Client 负责工作站授权、收件、附件和确认。旧的三参数 CreateTextMessage 仍兼容，新代码使用 CreateSessionTextMessage 明示用途。
- [MaiIMC.h](MaiIMC.h) 提供 C ABI，maiim_chat_create 只生成普通发送请求体，由宿主发送给同一账号消息服务。静态库分发时按引用顺序合并成单个 MaiIM.h，仓库内源码按职责拆分。原生会话组件 [SessionClient.h](SessionClient.h) 通过 SessionTransport 承接创作中心和连接器，随两种原生目标的静态库一起构建。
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

SDK 与 MaiChat 桌面版共用 [VERSION](../VERSION)，只在该文件维护三段数字版本。构建请使用完整仓库，保留 `MaiChat/IM`、`Conversation`、`SessionIM`、`MaiAgent/third_party` 和已有构建脚本。SDK ABI、传输协议及移动端应用版本独立管理。Android 构建会检查 SDK 与宿主的 VERSION 完全一致。

从主仓库根目录执行当前系统对应的命令。

```sh
python3 MaiChat/MaiIM/build-sdk.py --target darwin-arm64
python MaiChat/MaiIM/build-sdk.py --target win32-x64
```

需 Python 3、Perl、CMake 3.22 或更高版本。Mac 使用 Apple Clang、make 和 libc++，部署目标为 macOS 11.0。Windows 在具备 Perl、nmake、lib.exe 的 Visual Studio x64 开发者命令行构建，使用 MSVC Release 动态 CRT。脚本先跑本机 CTest，再安装到 `.cache/maiim-sdk/<target>/`。跨仓消费者只编译自己的桥，链接 `manifest.json` 中指定的库。核对目标、ABI 1 和 sha256 各项，随包保留两份许可证。不要将平台账号凭据放进包或日志。

## 随 MaiChat 发布

[发布流程](../../docs/releases/README.md)要求两个平台使用同一标签和源码提交。消费端指定标签和平台，从 `https://github.com/wanhongqing123/MaiChat/releases/download/<标签>/` 下载 `MaiIM-SDK-<去掉前导 v 的版本>-<平台>.zip` 和同名 `.zip.sha256`。先核对外层校验文件，再按白名单解压。包内 `manifest.json` 的 `version` 与 MaiChat 桌面版本一致，预发布后缀仅保留在标签和资产名中。`release_tag` 和 `commit` 标识宿主版本和完整提交。核对目标平台、ABI、文件名和四项内容哈希后再缓存或链接。两份许可证随包保留。

## 调用约定

- 每个已认证身份创建一个实例。工作站传入 `{device,self,human,peers,expires}`。device 是安装 ID，其他字段来自 claim 的 im。手机和 MaiChat 桌面代表主账号，device 为 owner，self 等于 human。peers 仅含已授权同通道的安装 ID 到 IM ID 映射。expires 为 Unix 毫秒。切换账号时停止回调并销毁实例。仅隔离测试可设置非零 loopback_port。
- 工作站 v1 帧必须包含字符串 `text`。仅当本人从 `owner/inbox` 向工作站非目录会话发送带有效附件的 `input` 时，允许明确传入 `""`。有配文时原样保留，纯空白、字段缺失或非字符串均拒绝。接收端须支持此约定。
- C++ 通过 `MaiIM::Client` 的 CreateCustomMessage 或 CreateFileMessage 传入原 v1 帧及可选附件描述的 JSON，SendMessage 返回 Step。Poll、Ack、GetDeviceList、DownloadFile 同样返回 Step。AddAdvancedMsgListener 接收原始投递，取消监听用 RemoveAdvancedMsgListener。回调发生在完成 Poll 的线程。不要在回调期间释放正在调用的实例。
- C 接口使用 maiim_create、maiim_call、maiim_free、maiim_destroy。所有输入是 UTF-8 JSON，每个返回字符串由调用者释放。create 操作输入 frame 和可选 attachment，结果中 message 交给 send。poll、roster 无其他参数，ack 带 ids，download 带 poll 返回的完整 message。
- 处理 Step 时，工作站可将 POST 描述的 path 和 body 交给下文的原生会话。沿用 HTTP 的宿主将 path 拼接至同源的 /v1/auth/studio/maiim/ 下，传 body 和当前账号或安装的 Bearer。PUT 和 GET 只使用 SDK 核对后的 url 和 headers，不发送账号凭证，禁用重定向。PUT 发本地原文件，GET 写入私有临时文件，核对长度后才对用户可见。
- 每次操作完成调用 Complete 或发送 `{op:"complete",ticket,status,body,size}`。POST 的 body 是 JSON 对象，文件步骤用实际字节数 size，网络错误传 status 0。每个 ticket 只结算一次，每实例至多 128 个在途操作。继续处理下一步 request，直到 ok 为 false 或得到 result。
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

## 原生会话传输

麦作客户端使用 `SessionClient.cmake` 中的 `MaiIM::Sessions`。C++ 入口为 `SessionClient.h` 的 `MaiIM::SessionClient::request`，C 入口为 `maiimSessionRequest`。两者使用相同的请求 ID、操作和 JSON 正文。SDK 统一完成封包和会话目录分页，授权与业务回执保持独立。连接、传输选择、按安装收件、版本确认和时间线都在本目录内。好友消息绑定到本地 Agent 的业务规则仍由 SessionIM 处理。

独立分发包与应用内构建复用同一份会话源码。原生 ZIP 在静态库中合入 OpenSSL、curl、SQLite，使用仓库自带 Asio 和 WebSocket++ 头文件。第三方声明附在 `LICENSE.MaiChat`，分发时保留包内的两份许可证。应用源码内的 CMake 子项目继续链接宿主现有的依赖和 `MaiIM::Sessions`，不要再链接独立包。

检查 `manifest.json` 的 `session_transports` 和 `session_system_links`。此前发布的 v7.1.19 工作站 SDK 只有传输抽象，不能只按版本号判断。使用原生会话时，通过 `#include <MaiIM.h>` 访问 `MaiIM::SessionClient` 或 `maiimSessionCreate`、`maiimSessionStart`、`maiimSessionRequest` 等 C 函数。回调在传输线程执行，销毁前应从调用方线程停止。C 接口也使用 C++ 链接器。

- macOS arm64 链接 `lib/libMaiIM.a -framework CoreFoundation -framework SystemConfiguration`。
- Windows x64 链接 `lib/MaiIM.lib ws2_32.lib crypt32.lib advapi32.lib user32.lib bcrypt.lib iphlpapi.lib normaliz.lib winmm.lib`。

会话直连优先尝试 QUIC，失败可回退到 TCP/TLS 或 WSS，配置 HTTP CONNECT 代理时使用 WSS。宿主需要提供可信服务地址、账号授权和 CA。代理失败时仍使用原代理重试。宿主按身份选择会话，工作站令牌不能注册创作中心设备或读取主账号历史。

### 工作站接入

用 `claim` 或 `renew` 返回的工作站短令牌创建独立 SessionClient，填写同一可信来源的会话地址和受信 CA，原生层支持包含多个证书的 PEM。刷新凭据只交给账号续期接口。连接建立后，按以下步骤驱动原工作站状态机。

1. 启动时先刷新名录、拉取未确认项。将工作站 SDK 的 POST 描述转成 `{"op":"studio.poll","id":"r1","body":{"captionless_input":1,"detail_version":1}}` 这样的 JSON，用 `maiimSessionSend` 发送。保留 SDK 请求体中的分页和能力字段，前缀固定为 `studio.`，其他操作见[服务协议](../../services/auth/README.md#工作站原生长连接)。请求编号与 SDK ticket 在当前连接内一一对应。
2. 收到 `{"type":"response","id":"r1","status":200,"body":{...}}` 后按编号交回 Complete。status 与原服务语义相同。断线后未收到回执的请求按结果未知处理，重试保留原消息 ID。上传和下载的原件依然用签名 URL，不把文件字节塞入长连接。
3. `studio.changed` 表示收件箱有变化。收到时继续拉取，`roster:true` 同时要求刷新名录。拉取期间到达的信号要保留至本轮结束，more 为真时继续翻页。先完成本地保存再确认，断线重连后重新读取。空闲只保留心跳，不需要 HTTP 定时轮询。

### 独立包回环验收

下面的 Mac 命令在主仓库根目录运行。将 SDK 指向解压后的五文件目录，先准备 services/auth 已有的测试依赖。网关与客户端仅使用本机合成数据。

```sh
set -e
SDK="$PWD/.cache/maiim-sdk/darwin-arm64"
OUT=$(mktemp -d)
SSL=$(sed -n 's|^OPENSSL_INCLUDE_DIR:PATH=\(.*\)/include$|\1|p' .cache/maiim-sdk/build/darwin-arm64/CMakeCache.txt)
bash services/auth/scripts/build-maiim-quic.sh "$SSL" "$OUT"
clang++ -std=c++17 -I"$SDK/include" MaiChat/MaiIM/tests/QuicSessionClient.cpp \
  "$SDK/lib/libMaiIM.a" -framework CoreFoundation -framework SystemConfiguration \
  -o "$OUT/maiim-quic-client-test"
MAIIM_TEST_BINARY_DIR="$OUT" node --test --test-name-pattern='native QUIC delivers offline' services/auth/maiim-process-failover.test.js
node services/auth/bench/maiim-transport.js "$OUT/maiim-quic-client-test" "$OUT/maiim-quic-gateway"
```

## 普通聊天和工作站的增量接口

- ChatClient 的 Connect 使用宿主当前账号的授权，检查响应中的用户身份。Disconnect 仅移除当前登录的在线标记。重连不切换 IM 提供者。
- FriendshipManager 的 WatchProfiles 按游标读取可见好友状态和头像，SetSelfAvatar 提交已有头像上传流程的稳定地址。
- GroupManager 支持 InviteGroupMember、MuteGroupMember 和 DismissGroup。MessageManager 支持 RevokeMessage。收到 recalled 后用原 ID 替换本地记录，再确认新的投递票据。
- ConversationManager 的 SetPreferences 支持单独更新置顶或免打扰，GetPreferences 读取账号设置。
- 工作站公开步骤的解析、分片归并与展示由应用层 SessionIM/MaiStudioConversation 负责。SDK 只投递消息。

## 通信排障

调用 `maiim_diagnostics()` 获取本进程最近 256 条结构化事件组成的 JSON 数组，空指针表示快照失败，用 `maiim_free()` 释放。环形记录跨客户端实例共享，进程退出即清空。Apple 平台也写入统一日志子系统 `life.ichat.maiim` 的 `delivery` 分类。宿主仅在本机排障时读取，勿上传完整日志。

用 `frame` 查同一消息的各次投递，用 `group` 查桌面回复的分段，用 `receipt` 关联确认。状态 0 表示宿主没有提供有效响应，`outcome_unknown` 表示服务端可能已接受提交。详见[通信排障验收和取证说明](../../docs/diagnostics/2026-12-29-maiim-delivery-logs.md)。
