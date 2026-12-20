# Session 退出重进和两种 Codex 正文投递

北京时间 2026-12-20 09:44–09:48，macOS arm64。主仓基线 `1f22639e5`，CodexAgent `23d72cbb5`。为隔离已有的服务端工作区变更，从 `v7.0.1`（`c3c34dbed`）提取 SessionSync 和 services/auth。其服务端业务源码与 `f8baa016c` 一致。仅使用本机回环、临时证书、合成账号、内存服务端库、查看端临时 SQLite，无真实用户数据或付费请求。

## 可复现操作

以 `build-maiim-quic.sh --with-test-client` 编译网关和客户端，复用 Mac OpenSSL 构建和服务依赖。沿用 `bench/maiim-transport.js` 的两个登录、QUIC 代理和本地分页，查看端进程重启时复用原安装、登录和本地文件。宿主保持在线，目录代次不变。预期重进后能看到期间新增的消息和同一条回复的最终版本。

1. 订阅后收到消息 1。调用 `local.watch` 隐藏页面，宿主发送 2，恢复可见。没有收到 2 的界面更新，显式读取本地页可读到 1、2。iOS 的 `setPageActive` 只更新可见性，同一远端会话再次选择时提前返回，普通刷新也跳过远端会话。此项只验证 C++ 回调和本地页，未对真机界面作结论。
2. 关闭查看端并等待进程退出，宿主发送 3、4。重新连接、登记、收到目录后，在重新订阅前发送 5。订阅后发 6。期望 1–6 各一条，实际只有 1、2、6。远端历史调用、服务端消息行、变更行和广播信封均为零。
3. 同一消息 ID 依次发送 A、AB、ABC，查看端始终只有一行。查看端退出后同 ID 发布最终版本 ABCD，宿主收到 published=1。重进时 room.follow 返回 busy=false、零行；收到另一条消息后原行仍为 ABC。显式重发同 ID 的 ABCD 后，本地只有一条 ABCD。

## 代码与边界

桌面内置 DesktopCodexBackend 启用 completed_agent_messages_only，native.rs 在投影前过滤正文开始及文本增量，每个已完成的助手消息可分别显示。外部 HostCodexSource 接收 item/agentMessage/delta，DesktopCodexSyncHost 按消息合并，通常以 100 毫秒定时器批量发布当前正文快照。HostCodexConnectorTest 的 independentHostRoundTrip 和 parallelApprovalsAndStops 在隔离 HOME 通过。离线用例是协议层合成修订，没有运行真实模型。

session-sync-service.js 的 forwardLive 仅向当前订阅者投递，follow 恢复当前控制状态，MaiSessionReplica 的 readLocal 只读已落地内容。完整消息和最终修订均可能错过。建议返回页面时重新读取本地更新，断线时由宿主按查看设备确认的变更序号补发，结合消息 ID 及修订去重，避免重放会话操作。未修改业务代码、发布或部署。

测试客户端 SHA-256 为 `f5310e0356828f892e0a0a951a636f03d8780cf6caac8dfbebf8b265a765c243`，网关为 `0f4558a69af38a255da931a92e8868c99cdf44d059e1965f3c75ed08a98c86d5`。临时测试目录已清理。
