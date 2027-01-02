# 工作站远程命令审批及两条既有审批路径

2027-01-02 北京时间 23:32 起，macOS、iOS、Windows 和 Android。用户从 MaiChat 的工作站会话发起任务，电脑出现「允许执行命令」，手机只有「请在电脑上审批」。期望手机展示同一个命令，能拒绝或允许一次。任意端决定后，其余端收起卡片，重复、过期或换授权的决定不得触发新操作。

## 路径核查

- Codex 连接器的 DesktopCodexSyncHost 已把权限选择映射到实时请求的实际 choice key，无法安全映射时仍需在所属电脑处理。使用 run_connector_session_sync.cjs 的 same-account 本地 WSS 场景，实际请求和回执回环 3/3。
- 创作中心的 DesktopSessionSyncHost 按房间和请求核对未决权限。iOS 原有 AIPermissionCard 经 model.action 回传。macOS Cocoa 运行 remotePermissionButtonsUseSharedWireDecisions、maiimControlsStayBoundToTheOwnerAndTarget，含初始化清理 4/4。
- 工作站原来只发 progress 状态，SDK 与服务端也未定义对应的所有者控制帧。模拟允许一次在原版本返回 400。SDK 和服务修复 `031e6cdb7`，iOS `ce9416c3e`，MaiStudio 的 maistudio/main `529b6fde8 和 041bcd372`。

## 行为与验证

- 原生 MaiIM 上由账号本人发起的可审阅命令，电脑和远端使用同一个未决回调。卡片按独立 UUID 识别，审批者只能选择拒绝或允许一次。原始输入编号、设备、会话、执行轮次和授权分别核对。命令过长、没有原始命令、文件、额外授权及问题等情况保留原电脑入口。过期后不能靠重连续期。
- 服务端测试 66/66，SDK 6/6。MaiStudio 用新 SDK 重新链接 Node 桥接，合并 Antigravity 权限设置后 TypeScript 主进程检查与 27 个文件 270 项测试通过。包括 ACP 的 CommandLine、拒绝、一次选择、重复、错会话、断线、终态及 SDK 控制帧投递。
- iOS 26.5 模拟器使用独立回环服务，原生 SDK 收发真实测试帧。DesktopLoginUITests/testStudioMaiIMDelivery 两轮通过。检查截图后收紧短命令卡片，键盘弹出时能看到完整短命令、说明和两个按钮。拒绝与允许一次均核对了工作站实际收到的帧，模拟电脑先决定也会撤下卡片。Swift 收件箱脚本通过。iOS 7.1.4（415）真机包签名与开发推送预检通过，主程序 SHA-256 为 `b5c49744b7efde1a797ea41e90bbe451186afd2ced67122283e8ede0f4961e54`。真机未连接，未安装。
- 使用模拟账号、模拟命令和合成数据，不对真实待批命令做任何选择。未部署、未替换用户正在运行的程序。启用时应先上线会话服务和支持控制帧的 MaiChat，再使用含该 SDK 的 MaiStudio。旧版本继续在电脑上处理。
- 追加并发回归时，两条并发命令原先一起到达，单卡客户端会用第二张覆盖第一张。MaiStudio 041bcd372 改为按电脑的审批顺序逐项发布，上一条决定的重放不能处理下一条。断线重连只刷新有效请求，原有截止时间不变。已复测电脑离线时处理、恢复连接后补发关闭通知。
- 客户端共用提交 `06baee137`。Mac Cocoa 在 100%、150%、225% 分别复验 studioApprovalDecision、studioApprovalLifetime、工作站聊天历史、附件及草稿，每档 7/7（含初始化和清理）。检查两档窗口截图，隔离启动本机构建 bin/MaiChat.app，PID 85546，正常退出。Windows 和 Android 的[验收记录](2027-01-02-workstation-approval-win-android.md)包含模拟回执、断开授权、独立 JNI 及未验证边界。
