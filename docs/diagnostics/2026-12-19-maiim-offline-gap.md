# MaiIM 同账号 Session 断开期间的消息缺口

北京时间 2026-12-19 11:44–11:46，macOS arm64，Node 22.19.0。主仓 `main` 基线 `1f22639e5` 加现有工作区，运行本机 `services/auth` 的 `createServer`、`createSessionSyncService` 和内存 SQLite。`v7.0.1`（`c3c34dbed`）含 `4883d1ca1`，`MaiSessionReplica.h`、`MaiSessionTimeline.h` 与当前工作区一致。本次未改客户端或部署服务。

## 操作与预期

1. 回环 WebSocket 模拟同账号 Mac 宿主和 iPhone 查看端。双方发送 `presence`，协商 `maiim_version=1`、`maiim_sync=1`、`maiim_local=1`。手机读目录，按 Mac 登录、槽位、房间和代次发送 `room.follow`。
2. 宿主发送两个独立消息 ID，保持原订阅。手机断开，等待 `sync_devices.last_seen=0`，再由宿主发布一条新 ID。原登录、同安装重连并重新订阅；再改为同账号、同安装、新登录重复一次。每轮重连后另发一个独立消息 ID。
3. 预期两次离线期间的消息均能补到且不重复。实际发送 6 条均返回 `published=1`，查看端收到 4 条：保持连接的两条和两次重连后新发的两条。两条断开期间的消息均未收到。两次 `timeline_scope` 未变，订阅响应不含消息；`history` 和 `room.sync` 均返回 409。`sync_room_messages`、`maiim_room_changes`、`sync_envelopes` 均为 0 行。原 `node --test maiim-live.test.js` 通过，其契约只要求转发未来变更。

## 结论和边界

`4883d1ca1` 调整为查看端仅存本机已收消息。`session-sync-server.js` 断开释放订阅，`session-sync-service.js` 的 `forwardLive` 仅发给在线订阅者；实时路径跳过正文持久化，`follow` 只返回当前运行和控制状态。客户端 `MaiSessionReplica::readLocal` 只读本机记录。操作回执不是消息正文，恢复回执不能补齐时间线。该现象在单节点即可复现。

未操作真机或生产账号，未模拟实际页面生命周期。纯切页但连接及订阅未断、普通腾讯 IM 好友聊天不等同本用例。若保持服务器不存聊天历史，建议由宿主按查看设备上次确认的变更位置补发消息更新和删除，按消息 ID 合并，避免重放输入、审批和停止。需另行确认宿主也离线时是否要求立即可读。
