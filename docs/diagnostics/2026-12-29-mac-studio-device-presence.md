# 工作站在线状态合入与 Mac 复验

2026-12-29，北京时间 16:56 起，Mac arm64，macOS 27.2，Qt 6.12.0，Node 22.19.0。

## 交接和范围

- 增量包 15459 字节，SHA-256 为 `9a13ff7112b48b7114d114c460e83c7cd8837eb024ac8df6870561b656974090`。核对 `155a7515e` 为 `f279bff41` 的祖先，`fbe84f7b3` 的两个父提交依次为 `f279bff41`、`b243c29e0`。以整个增量头合入本地 main，提交 `7236e0356`。
- 合入前后交接代码树一致，`MaiChat/desktop` 为 `1c3ce489efc1072a0e5a7f8a2fd5712957fe534e`，`services/auth` 为 `eba0da577390da750c214e3a3e351aab490fcb0a`。目录行优先按 StudioSessionIdRole 绘制机器人。最近消息和通讯录以四参数 drawStudioAvatar 绘制设备。标题及目录图标读取同一名录，未恢复旧的 StudioSessionIcon 控件或设备编号。

## 操作与边界

从通讯录打开测试工作站，查看会话列表。从最近消息进入 Windows 会话，保留配文草稿，模拟设备掉线，刷新名录后核对标题和头像颜色，再模拟重连。核对另一台 Mac 的图标、选中会话、机器人配色、未读徽标和附件草稿。

服务以前只提供授权信息，设备断开时授权仍可能有效。现在主账号名录按连接状态提供提示，HTTP 轮询设备保留 30 秒在线提示。桌面随名录刷新更新，旧服务缺少 online 时保持原显示。授权与离线投递规则不变。

- 本机在 `services/auth` 执行 `node --test studio*.test.js`，5 个文件 52 项全通过，含断线重连、HTTP 在线提示到期和离线收件。Windows 端回报合并后原生 100% 和 150% 各 31/31，服务 52/52，便携及解压 smoke 通过。
- 16:59，Mac 复用 `.cache/mac-local-history-20261209/build/bin`，重编 maichat 与 main_window_layout_test，模拟名录和隔离测试主目录。Cocoa 原生 12/12、offscreen 150% 12/12、工作站路由及历史补测 8/8，组间有重复，均含初始化和清理。查看断开和恢复时的截图，标题与最近消息中的 Windows 图标同步变灰和恢复蓝色，Mac 会话与 Windows 草稿仍在。离线目录显示灰色平台图标和离线文字，机器人仍有独立颜色。结合像素测试核对通讯录断开与重连、目录行与普通 IM 排版及未读。
- 开发应用 `MaiChat.app/Contents/MacOS/MaiChat` 的 SHA-256 为 `c486cc4601d088886c63e99873e9d4c63f12dbcd533172454c7b97efea15b0ec`，MaiIM 和腾讯 IM 配置各一次 `--smoke` 均返回 0。现装 `/Applications/MaiChat.app` 保持 7.1.21，进程 67687 于 16:08:20 启动。未操作线上账号，未替换安装、推送、部署或发布。
