# 外部 Codex 连接器：正文、时间和离线缺口

北京时间 2026-12-19 14:01–14:06，macOS arm64、Qt 6.12.0、Node 22.19.0。主仓 `main` 基线 `1f22639e5` 加工作区服务端预览改动。仅使用回环、合成账号、现有测试程序模拟的 Codex 和临时用户目录。没有连接实际 Codex 账号或修改产品、安装包及线上环境。

## 操作与预期

1. 在外部连接器同一轮内接收用户输入、助手正文开始、文字增量、工具审批和助手正文完成，检查查看端的消息编号、时间、正文及本地条数。
2. 模拟在收到正文增量后手机退出，保持 Mac 宿主在线，以同一编号完成正文并结束轮次。手机以原账号、安装和登录重连，重新订阅。期望能得到完整内容，不产生两条未读，不用重连时间覆盖原时间。

## 结果

- `HostCodexSource.cpp` 的 `project` 用 `turnId/itemId` 标识行。`item/agentMessage/delta` 对本轮仍活跃的项产生 `MaiConversationTextDelta`，`ConversationSourceView.cpp` 按消息及片段编号追加。`DesktopCodexSyncHost.cpp` 也会合并并定时发布未完成正文快照。`item/completed` 提供整条正文；`turn/completed` 清理活动、审批和提问状态，不重发所有正文。与内置 Codex 的 `completed_agent_messages_only` 不同。
- `HostCodexSource.cpp` 实时和历史投影在有开始时间时都用 `startedAt × 1000 + item 序号` 作为 `createdMillis`，实时完成时间另存。`ConversationSourceView.cpp` 的文字时间取创建值显示为 `HH:mm`。同一轮多个正文通常显示同一分钟。跨端 `displayId` 也含该值，不能简单把它换成每次更新的时间。
- 复用 `.cache/mac-local-history-20261209/build/bin`。`host_codex_connector_test independentHostRoundTrip parallelApprovalsAndStops` 与 `conversation_source_view_test toolRowsOmitTimeButKeepTextTimestamps` 通过。连接器测试程序 SHA-256 `1249bb3fe23e50dec00a338806e53e8d8fb80c9d8a23e360026404786533e0cc`。
- 原 `run_connector_session_sync.cjs` 对 `desktop_codex_host_tools_test` 的首次跨端场景失败。定点记录显示模拟手机未协商 `maiim_actions`，宿主已启用，服务端没有收到 `session.invoke`。共享 C++ 层会在能力缺失时拒绝；正式 iOS 的登记包含此能力。原测试还期待重试回执全字段相等及下载打开前历史，与当前摘要和本地记录契约不同。原测试未改，不把这次失败算作通过。
- 仅在临时副本中补齐查看端能力、先读取本机页并订阅、按稳定用户消息 ID 和成功状态检查重试，记录查看端事件，仅验证同账号部分。复用原 Qt 构建对象重链接，临时程序 SHA-256 `700b76d16f9900109e6f38d10c0ef759f5f05f88fed7bae91d932b1278a3ea3c`。图文、纯图、混合附件三次回环均收到 `stream` 后更新为 `A finished`，同一行编号和 `created=1700000000001`，用户行为 `1700000000000`。本机最终两条记录，不含半截正文及打开前的 `saved answer`。未覆盖后半段跨账号好友测试。
- 另用原 `createServer`、内存 SQLite 和两个 WebSocket 做离线实验，`hcx_test` 使用 `invoke_epoch` 订阅。手机收到 `partial` 后关闭，等待 `last_seen=0`；Mac 发布同 ID 的 `complete` 且 `busy=false`，返回 `published=1`。同登录重连，分区与代次未变，`room.follow` 返回空闲、零条消息，后续新消息能收到。按 ID 记录的旧行仍是 `partial`，服务端 `sync_room_messages` 为零行。这是协议层复现，不是实际手机界面验收。

## 结论

状态更新不等于正文送达。若补齐离线消息，应覆盖同一消息的最终修订和离线期间新完成的各项，不得重发操作。若要与内置模式一致，需单独决定是否停止展示连接器未完成正文。显示时间与稳定排序、去重编号应分离。临时测试源、可执行文件和探针在验收后清理。
