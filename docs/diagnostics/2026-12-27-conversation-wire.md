# 统一会话消息协议验收

2026-12-27，macOS，起点 39d8a0894。

## 复现与预期

- 用同一轮的两段正文、两组工具和最终答复，对比 IM、创作中心、Codex 连接器、远端会话及工作站。保留原始顺序和身份。只允许相邻工具折叠，更新同一项不能移动它。
- 同账号发布快照后在接收端重读。工作站先交付结束标记、再逆序补发并重复分片。只显示完整正文一次，结束标记不顶掉正文，消息确认不能结束轮次。
- 尝试在其他会话读取、未知版本、重复片段 ID、工具输出和本机文件路径。接收端必须拒绝或在投影时排除，显示消息不能产生执行权限。
- 检查原因。Qt 的 Codex 与 MaiAgent 分别手拼远端 JSON，IM 展示投影只有文本与引用，工作站维护单独的正文数组。已有会话模型可以复用。

## 实现和复验

本记录随代码同一提交，基线 39d8a0894。会话展示值和编解码在 Conversation。应用适配器在 SessionIM。保留 MaiIM 原有工作站文本分片 API，SDK 目录、原生 Codex 连接协议与线上线路不变。参见[协议与独立编译步骤](../../MaiChat/Conversation/WIRE.md)。

1. 现有 Mac Release 的步骤截图有两组 Shell，中间有一段可见正文。改后用同一用例比较，仍按 2 次、正文、3 次、正文的顺序。新增 IM 图文顺序、工具摘要、未确认草稿、零退出码和缺失状态覆盖。
2. 首轮同步有两项失败。定点检查发现 Qt 读空行时隐式插入 parts，草稿或无可见项的 assistant 行失去 id。改为无副作用的 value 读取，保留既有无正文的轮次元数据。长会话测试还观察到注册前的事件经有序工作线程回到 Qt，单次 processEvents 未排空。用同一任务队列的完成回调确定测量起点，保留注册时零历史回填和随后只发一行的断言。
3. 复测两个现场用例通过。Mac Qt 6.12 Release 的 desktop_session_sync_host_test 124 项通过。另一个仅限本地 TLS 的图片测试在独立环境通过。run_connector_session_sync.cjs --same-account 三组本地 WSS 通过。使用项目连接器夹具和临时账号，没有调用付费模型或生产服务。通用 desktop_codex_host_tools_test 首轮 9 项通过，56 项需要专用环境跳过，未作完整 Codex 运行时验收。
4. conversation_protocol_integration_test 8 项、conversation_source_view_test 51 项通过。工作站原生窗口测试检查 7 秒 AAC、分片乱序、重复、工具卡和最终答复。真实 MaiIM 客户端接本地模拟 HTTP，先送 result 再用两个投递 ID 重发同一公开步骤。共收到 12 个投递确认，新增三行依次为输入、唯一的中间正文、最终回复。单独检查跨会话、跨输入、未知版本、非终态工具和伪造操作均拒绝。人工核对工作站和连接器截图。未发起真实好友通信。
5. iOS 26.5 模拟器 Debug 7.1.4 (302)，testStudioComposerFromContactsOwnsBottomEdge 和 testStudioHoldToTextUsesCurrentConversation 通过。核对截图中先有检查说明，随后 1 条 Shell 摘要，再有缓存进度和最终回复。另用 MaiStudio 原编码样例让结果先到，每次收包后重建 Swift 收件箱，长答复 UTF-8 字节一致，去重后两条未读。
6. 独立 C++17 编译测试未链接 SDK、Qt 或 Agent。Conversation CTest 7/7，MaiIM 独立 CTest 5/5，类型声明通过 TypeScript 严格检查。测试向量按 JSON 值比较，整数 0 和浮点 0.0 同义。首次整包编码比较发现这一表示差异，补充了重新编码稳定性校验。

## 产物及边界

- Mac 7.1.15 本地 Release 应用 --smoke 退出 0。主程序 SHA-256 为 ff5c6a3c6a35c8f41ff41e5cfb3d6c132f11964cf0dfe27f7d49900b6677b8ea。
- iOS 模拟器 MaiChat.debug.dylib SHA-256 为 67b0b2a34eb2b21d931b5d137101eaae506b33f35a9a1093b1b886c0530091ca。
- 暂存证据 .cache/unify-1227 包含截图、测试报告和从现有 WebRTC 源码缓存恢复双架构 Mac 框架的步骤。原构建脚本的 lipo 校验失败且打包缺头文件。本机使用 lipo -archs 确认 arm64 与 x86_64，按锁定版本的 sdk/BUILD.gn 复制伞头引用的 85 个头文件并修正其 RTCMacros.h 相对引用，重新校验本地框架。未改上游源码、仓库 WebRTC 构建脚本及已发布产物。新机器从零构建仍需单独处理该打包问题。
- 未替换用户运行中的应用，没有安装 iPhone 真机、验证 Windows 或 Android 新协议、修改其他仓库、启用线上新格式或发布。外部发送端仍需协商新格式，完整生产链路未验收。
