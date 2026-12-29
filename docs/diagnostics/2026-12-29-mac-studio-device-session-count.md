# 桌面工作站头像会话数的 Mac 复验

2026-12-29 17:16 起，北京时间，Mac arm64，macOS 27.2，Qt 6.12.0。

## 合入范围

收到 Windows 端 3459 字节增量，SHA-256 为 `58a934e634679847e8719f59997099c0452532c2607e45d3b15a4121dd3e1919`。已核对前置 `fbe84f7b3`、代码 `0d66aefee` 和本地合入提交 `02b4b8c17`，两端 desktop 树均为 `2c50bf51f1b811a9c986c15fd288b5fce12ab84d`。共用 Qt 代码改动限于 StudioSessions、MainWindow 和窗口测试，未修改在线状态协议。

## 场景与预期

- 打开通讯录和最近消息，对照同一台设备的完整会话目录。两处头像右下角显示会话数。空会话计入，历史、草稿和未读数不额外计入。标题和具体会话的机器人不附加设备计数，旧设备序号保持移除。
- 验证版本化目录从 3 条变为 2 条，旧修订不能覆盖，更新为空目录时隐藏角标。旧版列表通道只有收到匹配的结束帧才计数，其他设备未取得目录时隐藏。
- 保持授权有效并模拟 Windows 工作站断线、恢复。离线沿用已取得的会话数并置灰，重连恢复颜色。检查另一台设备、草稿和红色未读提示。

## 验证

复用 `.cache/mac-local-history-20261209/build/bin`，重编 main_window_layout_test 与 maichat。开发应用 `MaiChat.app/Contents/MacOS/MaiChat` 的 SHA-256 为 `aeb981d36a180cf841743aa2ac2207908171e2fbe196f3a7764a0e5932e4dc90`。

- `studioDirectoryHeaderShowsDeviceAndSyncState`、`studioSessionsUseOrdinaryComposer` 在 Mac Cocoa、offscreen 150% 和 offscreen 100% 均通过。三组分别为 12/12、12/12 和 8/8，含初始化、清理及重复用例。覆盖目录变更、空目录、过期修订、重连、草稿、排序、未读和附件。Windows 端反馈 100% 和 150% 各 31/31。
- 查看通讯录、两台设备最近消息、离线及恢复和目录未读截图。Mac 工作站显示 6，未取目录的设备无数字。Windows 工作站显示 1，断开后保留灰色 1，恢复后重新着色。标题没有数字，机器人行的未读仍为红色。
- 使用临时主目录和模拟设备，未连接实际工作站。MaiIM 与腾讯 IM 两种配置分别运行开发应用的 `--smoke`，均返回 0。现装 `/Applications/MaiChat.app` 保持 7.1.21，PID 67687 于 16:08:20 启动。未推送、替换或发布。
