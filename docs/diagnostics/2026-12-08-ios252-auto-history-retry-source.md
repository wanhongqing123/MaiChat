# iOS 252：自动历史分页与结构化重连提示源码

2026-12-08，Mac/iOS 本端。用户后续明确取消 PC/iOS/Android 的“加载更早消息”按钮，滚动接近顶部自动加载并保持阅读位置，同时要求所有耗时读取/解析在后台。随后紧急增加模型网络恢复进度。此提交收口 iOS 来源代码，未把未完成的共用消息视图迁移或“引用”标签删除夹带成已完成。

## 历史分页

- 私聊与群聊删除手动入口及其占位高度。复用同一 `MessageScrollPositionReader` 上滚意图：最少主动拖动 24pt，接近顶部 240pt 时触发；没有行 onAppear 自动遍历全部历史。
- 本机缓存/持久化历史优先显示，不再把每次本地翻页阻塞在远端工具历史扫描前。首次远端同步仍保留既有有限扫描；后续一次动作只续取一页，保留请求单飞和读完退出 loading 的 defer。
- 群聊也走同一滚动入口，以原首消息 ID 恢复锚点。创作中心去掉“查看更早消息”按钮，并使用同一个 reader 的上滚预取阈值。
- SQLite 页读取使用既有 `LocalChatHistoryPersistence` 后台队列，MarkdownPreparation 沿用后台准备。消息原文、数据库和游标模型未重写。

此前正常 251 在连接的 iPhone 上由用户授权保留数据安装，并在真实普通会话人工入口的一次原生 UI 测试完成读取：1.65s 后入口恢复，25.657s 整槽 1/0。正常无参数重启读回 4.0.4(251)、PID 27259，两次同一新 bundle 下的进程检查一致。该回执只代表当时的 251，不冒充当前 252 已安装。

随后无按钮方案在模拟器同一实际页面通过 `testDatabaseHistoryLoadsOnePageAtTop` 1/0：2544 条自有 SQLite 历史，首屏 20，向上手势变为 40，没有按钮、没有程序布局触发连续翻完数据库。证据 `.cache/ios-history-loading-20261208/auto-page.xcresult`。这是加入紧急 retry UI 之前的分页回归，不把它算作重连提示的 GUI 验收。

## 结构化重连状态

Native 来源 `b22e40386` Core typed `ModelRequestRetrying`，共同桥 `2cabebd13` snapshot 的可空 modelRetry 六字段。Swift `ConversationRetryStatus` 只读数值、核 session/active turn/busy；不同账号模型实例、Session 切换和远端 login/turn 变化会清掉旧状态，不根据英文 detail 猜次数。

iOS viewport 显示临时 overlay，不往消息数组或模型上下文添加“重试”正文，不因提示出现/消失改变滚动高度。有限恢复显示实际 attempt/limit，持续等网由 typed bool 另显说明；成功出字、结束、取消等由共同桥清除。最后错误仍沿既有错误路径呈现。

## 当前本端验证与限制

- Foundation/XCTest CLI 直接编译同一个 `ConversationRetryStatus.swift` 模型，正式四槽实际执行 4/0：typed roundtrip、外国 Session/turn/终态拒绝、持续等网 bool、非法次数/延迟。不创建 Cocoa 或模拟器窗口。
- 当前 252 正常 Release `xcodebuild build` 后台编译成功，同源 MobileAgentAdapter 与 Swift 消费已链接；原生 typed retry cache plain/ASan+UBSan、正式 CMake 无 GUI 目标均退出 0。
- 共享 015 code-whitespace/cancellation 原 C 套与新增两套在本机 plain/ASan+UBSan 各过，共 6/6。该结果是 Mac CLI 加 iOS ABI 编译，不是剪贴板 GUI 实机验收。
- 本机 Core 八套首轮 6 过、2 失败；失败位于 Mac `/var`→`/private/var` 临时目录别名的既有文件边界/cleanup 夹具。只将 TMPDIR 指到同一个物理目录的 canonical 名称后两套均退出 0，没有改源码或断言。原失败日志与环境对照保留。实际 TLS selector、retry-domain 均退出 0；正常桌面 Release OFF/OFF 构建也成功。

证据分别在 `.cache/model-receive-errors-20261208/` 与 `.cache/ios-history-loading-20261208/`。用户此时正在使用 Mac 并明确禁止占桌面，故本轮只后台编译、CLI/loopback 验证、被动日志读取；不运行 Cocoa/模拟器 GUI、不修改/停止/替换正在运行的 App、不重发真实模型请求。252 未安装，新增重连提示外观、最新自动滚动真机完整路径仍待允许的验收窗口。iPhone 上最后已实证的是 251。

PC Creator/RemoteAgent/Android 由 house-maichat 消费共同契约并各自在目标端验证；没有用 Mac 结果代替 Android/Windows GUI 通过。消息展示合并、菜单完全对齐 IM、删除冗余“引用”标签，以及文件引用/错误反引号样本，仍是明确保留的后续本任务内容。
