# 移动端清单与 Windows、Mac 复核

2026-12-28 04:15，北京时间。复核主仓 `df86eb801`，桌面树 `b81e1cec57b880184883669029a438c039fd7b6c`，Android 树 `4fa85d183849f84ebf67511f749cba7076244c39`，CodexAgent `c55f9e0c97537b702b5876e9413871815afec2e1`。本机为 macOS 27.2 arm64。下表区分真机、模拟器、应用进程和单元测试。

| 清单项 | 已有证据 | 尚未覆盖 |
| --- | --- | --- |
| 移动端轮次与本地 MaiAgent | [输入、排队、子任务、翻页、工具与终态](2026-12-27-mobile-protocol-followup.md)经过共用核心和移动 ABI 回归。首条用户消息和排队消费时均保留实际轮次 | 未逐条检查个人账号的历史数据 |
| Android 工具卡、折叠和交替正文 | [同名卡片与重新挂载](2026-12-27-mobile-protocol-followup.md)有 PKD130 复测。审批拒绝、取消、失败、命令与正文顺序有 Android 主机和模拟器用例 | 模拟器上的工作站用例不代表用户手机已授权工作站 |
| 三条远端链路 | [界面和数据协议](../design/ios-mac-session-protocol.html)区分同账号、MaiStudio 与 Multi-AI Code 的收发方式。iOS 模拟器与[实际 Electron 工作站](2026-12-28-studio-ios-pair.md)完成扫码授权、指定会话文本和文件收发。另有[桌面所属端与 iOS](2026-12-28-session-tool-outcomes.md)联调和设备重连回归 | 工作站使用本机测试账号、模型和对象存储。未代替用户向真实好友发送测试消息 |
| iOS 推送和图标 | [真实锁屏和点击](2026-12-28-ios-session-push.md)有用户确认和投递记录，[图标](2026-12-28-notification-icon.md)在 364 上由用户确认。主屏角标从 1 到 0 在模拟器验证 | 真机桌面角标变化及正式商店版推送没有实测 |
| Android 通知 | [路由与点击](2026-12-28-session-notification-routing.md)覆盖无效、陈旧及跨账号路由。AOSP 模拟器实点通知栏，在同名会话中定位，页面销毁重建后仍正确 | PKD130 通知权限未授予。进程终止后的厂商离线推送未验证 |
| 头像、在线切换与重连 | [iPhone 与 iPad 两个独立应用](2026-12-28-native-chat-pair.md)验证换头像、在线、离线、重新连接。联系人快照同步更新，分组与选择不变 | 使用缓存色块和本机账号服务。真实头像上传及真实多账号尚未验证 |
| 群媒体、撤回、回执和多设备未读 | [群图片回归](2026-12-28-native-chat-pair.md)验证下载、单端阅读、另一端未读归零、双端撤回和重进。另有[共用 SDK 群音频和成员变动](2026-12-27-desktop-android-and-maiim.md)测试 | 没有切换线上普通 IM。原账号继续用腾讯默认线路 |
| 真机与构建 | 有线 iPhone 14 Pro Max 回读 7.1.4 (364)。365 已在本机签名并重新验签。Windows 端曾在 PKD130 原签覆盖 7.1.6 (312)。Mac 侧最新 Android Release 两种 ARM 架构编译通过 | 新签 365 未安装，最新本地 Android APK 未签名。没有覆盖个人设备或公开发布 |
| Windows、Mac | 共用 Qt 改动覆盖[未读路由](2026-12-28-session-notification-routing.md)、[工具结果及重启后读取详情](2026-12-28-session-tool-outcomes.md)。Windows 早期回归见[平台复查](2026-12-27-mobile-protocol-followup.md) | 尚无当前桌面树和新内核在 Windows 端的验收报告 |

## 当前构建上的独立复测

1. 用既有 macOS 构建目录编译主窗口测试与应用。将测试程序置于独立的应用目录，加载同编动态库、helper 与资源。以回环 HTTP 地址提供仓库中的笔尖图标，核对真实下载次数、设置页与侧栏，并在创作中心创建两个测试线程。程序 SHA-256 为 `e0327320c2407301e796d155433464b44184daa5a9259b59de9f487da1ff30e3`，主窗口测试为 `4d92b63cbc3935e01231ce5c19e5943200c242634a812ff1a1794f3b7b6afc80`。原安装位置仍有一个 7.1.13 进程，未替换。
2. Cocoa 全量 260 通过、2 失败、6 跳过。回环图片实际请求一次。截图中侧栏、设置页均显示笔尖，两个会话及原草稿正确。跳过的 5 项专用于 Windows。余下的 `imagePreviewNativeHandoffRecording` 另给临时路径运行，6 次手势记录通过。没有录制用户桌面，未验证合成器逐帧画面。
3. 打开添加菜单按 Escape，应把焦点还给按钮。执行缩放快捷键前，窗口应激活。原生套件中 `conversationAddMenuKeepsActionsAndAnchorsToButton` 和 `ctrlShortcutsZoomWholeUi` 在焦点断言处失败，单独复跑结果相同。系统报告 `CGSSessionScreenIsLocked=Yes`。同一二进制在 offscreen 模式下两项通过。此前版本原生通过。本轮需解锁后在同一构建上复跑，未修改产品行为或放宽断言。
4. 用本机 Studio 服务重跑 Android Debug 单测。核对 183 份 XML，1060 项中 1059 通过、0 失败、1 跳过。唯一跳过项 `interruptedLegacyDeletionRetainsOwnerMarkerAndCanRetryRemainingChildren` 在源码中限制为 Windows。Android SDK、通知栏与真机验证范围分别见上表。

解锁后，在仓库根目录用以下命令复测两项原生行为。

```sh
QT_QPA_PLATFORM=cocoa .cache/mac-local-history-20261209/build/bin/main_window_layout_test \
  conversationAddMenuKeepsActionsAndAnchorsToButton ctrlShortcutsZoomWholeUi
```
