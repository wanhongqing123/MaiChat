# 工作站离线时的 iOS 发送状态

2026-12-30 北京时间，macOS 27.2 arm64。iOS 对照版 d43517ed2，修复 ebe9e7236。模拟器为 iPhone 14 Pro Max、iOS 26.5，复用 ios-sim-voice-dd 构建 Debug。手机当时安装的是 7.1.4（382）。

## 复现要求

从好友列表进入工作站原会话，分别模拟有授权但电脑断开和授权失效但有服务器目录。发送文字和两张照片，检查键盘上方、原消息、草稿以及电脑重新登录后的回复。服务器接收后不等电脑回执、不据此开启任务动画、不提示重发。另模拟上传或发送异常，确认只有原消息右侧能重试，不能丢失已有草稿或重复执行。

## 定位

- 旧版曾把所有历史中状态为“未确认送达”的输入纳入执行提示。发送过程抛错、恢复未完成的发送都可能留下这个状态，无法从截图单独确定原因。e2ec32ecf 已将重试移至原消息。15:35 在模拟器复现服务器已受理但仍常驻“消息已排队，等待 MaiStudio 登录”。
- MaiIM.cpp 的 send 在服务器返回成功和有效 ID 后完成。工作站领取后用于清理邮箱的 ack 和开始执行时的 receipt 都在后续流程。账号服务按有效授权投递，在线标识不参与受理条件。无有效授权且有服务器目录才走 enqueue，仍受原安装、原房间、授权和过期时间约束。服务实现和 SDK 协议未改。
- 15:35 至 15:38，用独立收件箱脚本复现两个错误。服务器副本早于本机发送超时到达时，旧逻辑只更新已经显示重试的行，超时后原行又显示失败。保存输入期间同一授权续期时，发送前对比了包含旧到期时间的完整设备对象，合法请求尚未交给传输层就失败。两项新增断言分别在修改前失败。
- 修复后按当前有效的同一安装、通道和授权发送。服务器受理、离线入队、同步副本都能结束发送，任务状态仍由工作站单独推进。匹配授权的服务器输入记录能消除本地重试，清空公开历史或重启后仍有效。没有把公开历史正文写入本地发送日志。保留真实过期、只读和失败重试，未引入自动重发。

## 回归

- 15:35 至 15:41，services/auth 下执行 node --test --test-concurrency=3 studio*.test.js，59 项全部通过。新增用例在电脑在线标志为 false 时提交，取得成功及消息 ID，重复提交同一 ID 仍返回原 ID，随后电脑只取到一条，确认后邮箱为空。无授权的目录排队、过期、换安装及换授权由原有测试覆盖。MaiIM 的 darwin-arm64 Release CTest 6/6 通过。
- bash scripts/test-studio-inbox.sh 通过。覆盖先到副本、同授权续期、过期前排队与恢复、错误授权历史、确认后清理历史、重新读取、旧状态迁移、无回执、迟到执行事件与超时重试。
- 15:39 至 15:40，最终版本 MySettingsUITests 的 testOfflineStudioDirectoryAndDeferredReply、testStudioAlbumSendsWithoutSecondConfirmation 和 testStudioVoiceRetryKeepsOriginalAndDraft 均通过。检查截图，受理后键盘上方无提示，原消息一条，恢复后有一次回复。两张图片各自显示，文字草稿保留。模拟语音发送异常时右侧出现红色重试入口，重发后消失。
- 以上为隔离服务及模拟器验证，未连接用户工作站重演手机截图时的网络状态，未向实际会话发消息。

## 同步验收

15:39 在 b80c69299 验证 ba3d15628 对应的 desktop 树 206b606b23a49904e06ae61275d03d8fc7be6bbd。复用 mac-local-history-20261209/build/bin，Qt 6.12.0 arm64 Release，Cocoa 与 offscreen 两轮均无失败或跳过。agent_session_list_scrollbar_test 全套 11/11，conversation_source_view_test 的 modelsCommandFollowsSelectedProvider 和 remote_tool_detail_test 的 actualContextUsesOwnerSamplingAndPreservesUnknown 各 3/3，含初始化和清理。已看本机、远端连接器及创作中心四张原生截图，选中与普通气泡、电脑及手机来源、离线和 99+ 正常。未替换用户桌面程序。链接器仍有重复静态库和部分本机依赖部署版本高于 14.4 的警告，未验证旧系统。

## 真机安装前检查

15:42:53，ebe9e7236 构建的 iOS Release 7.1.4（387）通过深度签名校验及 install-device-push.py 预检，使用 MaiChat APNs Dev 描述文件，主程序 SHA-256 为 4a97cd727d9605f8bcfb9956f196ad113cf9ac159daeaf3178980c2660dad187。15:43 回读手机仍安装 382 且原进程在运行，未覆盖安装。新版真机打字及工作站断线、重连仍待验证。
