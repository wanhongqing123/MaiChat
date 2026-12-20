# Session 用户消息先于执行状态，服务端暂存待投递消息

北京时间 2026-12-20 10:59–11:25，macOS arm64，基线 `f0ecec94c`，实现 `cf88945af`。

## 操作和定位

发送文字，模拟先收到忙碌事件、输入回执、最后收到真实的用户消息。预期用户消息进入展示区之前不出现独立执行行，停止按钮和审批可正常操作，已运行任务的追加输入不重置计时。离线用例先在手机打开电脑 Session，手机退出，电脑发送最后一条回复后也退出。预期同一手机重新启动后收到该回复，确认后服务器清除待投递记录。

- Qt 的 ConversationSourceView 点击发送就按 pendingInput 创建执行行。回归测试在基线点击后立即失败。现在等输入回执和实际挂载的消息行，远端启动的轮次也核对已挂载内容。AgentChatPanel 以用户行挂载为准，RemoteAgentPanel 用消息与组件映射核实。正常的快速回复可以在显示执行行之前就完成。
- iOS 同时检查当前页的用户行和待发送气泡。Android 的 Markdown 排版异步完成，第一次只在状态回调里判断导致 7 项恢复场景缺少执行行。现在随同一次列表更新提交活动行，已在当前轮次正文中间打开的阅读窗口也可以恢复进度。
- 查看端写入本机 SQLite 成功后才确认准确的收据。主机断开、查看端冷开、晚到的旧收据、新修订、到期清理和推送不替代业务确认均有回归。部署细节见 [离线队列说明](../../services/auth/deploy/session-mailbox.md)。

## 验证

1. Qt 6.12.0 的 ConversationSourceViewTest 共 37 项通过，远端专项 8 项、本地 Agent 专项 5 项通过，计数包含初始化清理。复用 `.cache/mac-local-history-20261209/build`，Mac 应用以隔离用户目录运行 --smoke，PID 60418，退出码 0，主程序 SHA-256 为 `e063d6e1c48a0026e5c4d64444ebb9dd362775882b948590f9717647a7f5d1f4`。
2. iPhone 14 Pro Max 临时模拟器，iOS 26.5，运行现有回环服务和 testMaiIMInputsPipelineWhileOwnerBusyAndReceiptHeld。忙碌早到时无空执行行，延迟回执的截图中三条输入均在执行提示之前，确认和重启后记录可读。查看两张实际截图，测试账号另有腾讯 IM 70402 提示。安装与构建的 Debug 动态库 SHA-256 均为 `ee940a0820c9bf62cf76c3c81b4ee1ba32aa88193ce0d6fe3045d27978a0397e`。另编译开启 MAICHAT_SESSION_APNS 的模拟器版本。
3. Android 隔离 Debug 的 Java 和两种 ARM 原生目标编译成功。ActivityTail、OutgoingQueue 和 RemoteSessionSync 分别通过 10、17、25 项，共 52 项。未运行 Android 真机、iOS 真机、Windows 编译或实际推送。
4. 从提交内容提取独立服务树，node --test 298 项通过。包括工作区原有多节点预览改动时为 303 项。用 MAIIM_TEST_REJOIN=1 和 MAIIM_TEST_IP_ROUTES=1 运行原生客户端和 QUIC 网关，24 条消息、修订、删除、重启及查看端离线后宿主也退出的场景通过。最后一条回复在服务器待投递数由 1 变为 0。未在独立多节点预览部署验证跨节点离线接管。
5. 本次只使用模拟模型和临时数据。测试模拟器、临时用户目录及服务树已清理。未推送、未安装到日常使用的设备、未部署。
