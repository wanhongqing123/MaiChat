# Windows / Android 普通 IM 本地历史原则的只读核查

2026-12-09，工作树 HEAD 77255742。依据用户新明确的原则：发送、接收落应用本地库；
打开会话和上滚读取历史不再主动请求 IM 服务器。只读代码和调用链，没有修改产品、
运行真实 SDK 网络、读取账号/聊天，或将静态 API 调用当作实际网络次数。
本记录不把 iOS 现场的首屏等待根因直接代报为 Windows/Android 已复现。

## 私聊

- Qt 页面 `RemoteIMApplication::loadRecentPeerHistory/loadEarlierMessages`
  （1586/1593）使用现有 worker 的 `createSearchReader()->historyPage()`，包含本地
  工具卡，没有页面耗尽后的 SDK 回退。
- **Qt 仍有登录/列表刷新补拉**：`TimSdkRemoteIMClient::fetchConversationList`
  （1698）默认调用 `handleConversationListPayload`；其 1864 行为每个 C2C 调用
  `fetchRecentMessages`，继而 `fetchRecentMessagePage` 的 `api_->getMessageList`。
  请求明确 `msg_getmsglist_param_is_ramble=true`，首次20条，缺工具分片时按原 SDK
  anchor 继续，最多8页/4MiB。它是主动漫游历史补拉，不是实时接收回调。
  源调用点包括登录恢复及会话目录刷新；不能为去掉此 pull 整块删除联系人/目录更新。
- Android `loadInitialMessages/loadEarlierMessages -> loadMessagePage`（2420 起）
  只经 IO executor 调 `AndroidChatHistoryStore.loadConversationPage`，耗尽由本地
  `hasEarlier` 结束。审查范围未找到其调用 C2C SDK 历史 API。
- Android 名为 `restoreToolHistory`（2759）的函数也是本地：`toolEvents.restore`、
  本地 summaries/page，带账号/peer epoch 校验。不能按名称将它误删为 server pull。

## 群聊：两端仍有 SDK 历史路径

- Qt `selectGroup`（893）和 `ensureGroupHistory`（851）会调用
  `fetchGroupHistoryPage -> client_->groupHistory`；本地上滚耗尽时
  `loadEarlierGroupMessages:1351` 仍按 remote sequence fallback。
  `TimSdkRemoteIMClient::groupHistory:1100` 同样明确 is_ramble=true。
- Android `loadGroupMessages:1225` 虽先排本地首屏读取，在线分支仍在 1280 行调用
  `client.groupHistory`；即使已存在缓存也继续 SDK 请求，首屏完成/waiters 等待它。
  `TencentIMClient:1445` 进入 `getGroupHistoryMessageList`，另有 SDK cursor 查找和续页。
  不能称此在线路径已强制只读应用本地库。
- Android 打开群（MainActivity:2491）、上滚（2744）、host 只读工具
  （MaiChatIMTools:600）及群目录刷新（RemoteIMSessionController:1111）均可触发。

按新原则，后续实现应将 UI/host 历史完成条件、hasMore 和 keyset cursor 收敛到应用
本地页；清除主动 SDK 内容补拉及其专用游标/状态。原真实 message sequence 仍可能
服务排序、去重和 ACK，不能与补拉 cursor 一并删除。本次只确定入口，尚未修改或验收。

## 明确保留的边界

实时与 SDK 自带离线投递、入站 metadata/工具分片持久化、发送 ACK 写库、附件下载、
好友/群成员/已读元信息刷新均不等于历史正文补拉。用户明确的清空历史是写操作，
也不能仅因 API 名称含 history 而误删。已有接收 epoch、事务和成功后发布/ACK 不能旁路。

Creator 本机历史由 Core 本地 store 读取；远端 Creator 的 owner 查询是来源协议。
Qt `RemoteAgentPanel::requestHistory -> DesktopSessionSyncCoordinator` 的
`session-sync/history` 及 Android `AIAssistantController` 的 remote session read
不是 IM SDK 的 C2C/group history API，不能为本需求删除跨设备来源能力。

当前结论：Android 私聊页面/工具恢复与 Qt 私聊页面本身已走本地；Qt 启动私聊扫描、
两端群聊 SDK 补拉仍是明确残留。其他两项状态显示问题不在本次历史只读核查结论内。
