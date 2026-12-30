# Mac 连接器远端会话气泡

2026-12-29 北京时间 23:36 起，Mac arm64，Qt 6.12.0。增量 3672 字节，SHA-256 为 `4a3ed803310c390624d817ca09bda97ed09c07e537436eee1912038dec34be85`。前置 `edc87fe64`，含 Windows 上一轮侧栏验收 `f7b68850f` 和气泡代码 `f40dc9f49`。本地 main 合入 `564de7389`，两端 desktop 树均为 `dcfa18c92325cf4bef54ba9dd5f3bdb49d8971c4`。

## 操作与预期

从连接器侧栏展开 Windows 电脑，选择远端会话，点击另一会话的气泡，检查长标题旁的 99+ 标记，打开更多菜单并重命名。将另一台有同名同 ID 会话的设备从离线切到在线。预期远端行不再有终端方块，未选中为灰蓝轮廓，选中为实心蓝色，离线为浅灰轮廓。保持会话标识、目录顺序、未读数、重命名目标和本地运行图标。

## 构建与测试

旧桌面构建、WebRTC SDK 和编译缓存已清理，复用仓库固定 Qt Widgets SDK，在本机重新生成侧栏测试构建。仅针对 agent_session_list_scrollbar_test，使用隔离主目录和模拟会话。关闭远程桌面、OpenCV 和人像功能，保留 Release 定义并用 -O0 编译。未验收整套安装包或真实远端通信。

- 在 Cocoa 使用 QT_SCALE_FACTOR 1、1.5、2.25，在 offscreen 使用 1、1.5。五次全套各 10/10，通过且无跳过，包含初始化与清理。覆盖 remoteConnectorIconsFollowDeviceAvailability、selectionKeepsCatalogOrder 两种列表、选中行滚动、重命名、重连和滚动条。检查选中、离线与重连截图，确认无方形底，气泡轮廓、颜色和实心切换正确，99+ 与更多菜单可区分，本机任务指示保留。225% 的原生窗口高度受屏幕限制，底部条目在可视区外，离线和重连外观另在完整显示的窗口核对。
- 重建的测试二进制位于 `.cache/mac-local-history-20261209/build/agent_session_list_scrollbar_test`，SHA-256 为 `d3fdd2eb50ce8748cc7ad2ee70a345eeb9141aea6c913a6a0c85ed8b64a964ce`。此缓存用于后续侧栏测试，不能当作正式发布构建。未替换现装、推送或发布。
