# 麦作公共 IM 接口

桌面业务从 [IIMClient.h](IIMClient.h) 进入，iOS 普通消息从 [Swift/IIMClient.swift](Swift/IIMClient.swift) 进入。此目录的 C++ 代码只使用 C++17 标准库，能单独编译。自研、腾讯和以后的其他提供者在各自实现或平台装配处依赖这里的契约。

| 文件 | 提供给业务的内容 |
| --- | --- |
| [IMessageManager.h](IMessageManager.h) | 创建消息、发送、按 ID 查找、历史清理、回执。提交前只设置一个收件人或群 |
| [Message.h](Message.h) | 草稿、引用、附件、进度、发送收据及错误 |
| [IConversationManager.h](IConversationManager.h) 和 [Conversation.h](Conversation.h) | 会话页、未读、消息记录和查询结果 |
| [IGroupManager.h](IGroupManager.h) | 已加入群、建群、成员列表、移除成员、退群及群已读 |
| [IFriendshipManager.h](IFriendshipManager.h) | 好友列表、好友申请及审批、屏蔽、状态查询、删除好友和刷新 |
| [IIMEvents.h](IIMEvents.h) | 注册与移除监听。业务持久化首次插入后才发布新消息 |
| [SessionTransport.h](SessionTransport.h) | 创作中心和连接器的同账号会话扩展。独立于普通 IM 的启动选择 |

## 最小调用

```cpp
#include "IIMClient.h"

std::string sendText(IM::IIMClient& client, const std::string& peer,
                     const std::string& rowID, IM::SendCallback cb) {
    auto& messages = client.Messages();
    auto draft = messages.CreateTextMessage("hello");
    draft.clientID = rowID;
    return messages.SendMessage(std::move(draft), peer, {}, std::move(cb));
}
```

返回的操作 ID 用于关联本地发送记录。成功回调只表明服务端已受理。投递确认、已读、Session 执行回执分别处理。已有发送记录的重试保留原 ID 和原线路。

## 实现与装配

- Qt 的 [DesktopIMClient](../desktop/src/im/DesktopIMClient.h) 实现公共入口，启动时在 [main.cpp](../desktop/src/main.cpp) 注入账号 HTTP 和会话工厂。[ConversationSender](../desktop/src/im/ConversationSender.h) 只依赖公共消息接口和平台的行模型。联系人和授权关系以账号服务为准。现有平台登录、媒体及部分兼容事件继续由 [RemoteIMClient](../desktop/src/im/RemoteIMClient.h) 提供。
- iOS 由 [IMClientFactory](../ios/MaiChat/MaiChat/IM/IMClientFactory.swift) 装配发送、群和收件订阅。独立的 [IMSessionProvider](../ios/MaiChat/MaiChat/IM/IMSessionProvider.swift) 封装原生会话句柄。Swift 契约使用应用已有的值类型，跟随 iOS target 编译。
- 自研实现放在 [MaiIM](../MaiIM/)，腾讯实现放在平台适配器里。构建自研原生 SDK 的源码包要携带此目录。二进制包的导出步骤将需要的类型随 MaiIM.h 展开，消费者无需额外引用源码树。
- 普通聊天默认腾讯，进程启动时读取 MAICHAT_IM_TRANSPORT。修改后完全退出并重启。运行中的登录刷新、重连和失败不切线。工作站按自己的授权与启动配置装配。MaiStudio 自行维护 JS/TS 公共层，跨仓只统一协议与行为。

## 独立验证

在仓库根目录运行以下命令。测试只依赖此目录，两个注入实现复用相同的业务调用。

```sh
cmake -S MaiChat/IM -B .cache/im-contract
cmake --build .cache/im-contract
ctest --test-dir .cache/im-contract --output-on-failure
```

[目标类图](../../docs/design/im-contract-01.svg)描述完整规划。桌面两种实现已提供会话页、总未读和历史读取。腾讯的翻页锚点只在当前登录和当前会话中有效，历史读取不触发实时消息、下载和会话执行。已读范围、媒体、好友和群管理仍有提供者差异，不支持的能力返回 Unsupported。

[跨账号文字转交](../../docs/diagnostics/2026-12-27-session-relay.md)通过同一单聊接口传递自定义包。普通聊天和历史回放不会自动触发转交。账号侧校验好友关系，消息侧校验共享授权和队列认领。两边都要使用对应的服务版本。

桌面端 `SendMessageReadReceipts` 对自研消息按会话标记到指定位置。腾讯端只确认指定的实时消息，要求该消息明确请求回执且当前登录的 SDK 能找到对应原件。历史查询不登记待确认项。腾讯的 `GetMessageReadReceipts` 查询同一会话中本账号发出的、请求回执的消息，最多 100 条，按请求顺序返回。仅有会话时间、缺少消息 ID 的结果不能当成单条已读。实际能力还取决于 SDK 符号、服务套餐和群配置，失败不切换提供者。
