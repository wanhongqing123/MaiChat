# 工作站标题迟到时的 Android 和 Windows 验收

2026-12-28 14:50 至 15:01，Windows x64。Windows Qt 基线 `47550d56a`，同步 iOS 提交 `6f7b72300` 后 Android 修复为 `e2356b343`。桌面树始终为 `edecc73730062bbe35070d96526e534436c6a529`，Android 修复后的树为 `b1d9c315f64b9d0736543023d786a487789c9a07`。

## Android

1. 使用合成工作站输入，先投递当前账号的消息副本，稍后提供目录。修复前早到消息测试读到「测试电脑 · 143ef0e5-2af9-4bb3-9ae3-ac2a3c41cabf」。最近列表、设备目录和详情直接把地址当作缺失标题。
2. 现在最近列表与已打开的详情先显示「工作站会话 · 办公室电脑」，收到对应目录后原地显示「项目周报 · 办公室电脑」。设备目录只显示会话名。检查消息、草稿、未读和房间引用。加载期间不提前提示目录缺失。名称不赋予发送权限。
3. 输入和附件先于目录到达时，合并 150 毫秒内的缺失标题查询。恢复工作站历史时也可补齐。通过已有账号连接接收 studio.catalog，按当前账号、设备、安装、目录版本过滤。旧登录、错误安装和乱序目录测试通过。
4. JBR 17、Gradle 7.5.1，Android 定向用例 71 类 542 项通过，失败、错误和跳过均为 0。10 个修改文件与构建输入逐字节相同。只读 API 29 x86_64 模拟器使用去除 ARM 库的临时 Java 界面构建，3 个工作站仪器用例和 1 个临时截图用例通过，已看标题变化前后画面。
5. 本地未签名 Release 验证包 270689012 字节，SHA256 `e3ee7c4aaa842b4febd2a719850acc6f4dc8be87a4defefc258bb923bc89479e`。沿用上次已验证的 39 个相同原生库，核对 DEX 中的标题与目录入口。未重编原生库，未在真机替换应用。

## Windows Qt

- 使用 Qt 6.12.0 MSVC Release 的 main_window_layout_test.exe，SHA256 `d7d633253eec26b336a6f86320575582c2d4b00ea6d5c3441d46480a856832e4`。在隔离原生桌面设置 MAICHAT_TEST_STUDIO_AAC 指向合成 7s.m4a。100% 和 150% 分别运行 studioMaiIMUsesInstalledRouteAndAck、studioDirectoryFromServer、studioSessionsUseOrdinaryComposer，各 3 项通过，含初始化清理均 5/5。
- 迟到回包断言确认最近标题为「New project · Office」，详情为「New project」，原选中键和 1 条消息保留。另查主窗截图，显示「重新命名的设计」和「另一台的设计」，对应设备与草稿正确。
- 检查期间未发现运行中的 maichat.exe。构建缓存中的 maichat.exe 匹配 `bb5594c1e` 的旧记录。无法据此认定用户原截图的应用版本，也无法确认原窗口切换通讯录后的实际结果。未启动或替换用户应用，未发送真实消息，未改服务端或发布。
