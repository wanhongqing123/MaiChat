# macOS 本机 Codex 一键连接

2026-12-15 10:47–10:56 CST，macOS 27.2 arm64，Qt 6.12.0。复现基线为主仓 `14766c235`，修正为 `376d53010`，CodexAgent 保持 `7477da95f`。

## 复现和定位

从桌面左栏点击插头，直接按连接。预期无需填写安装路径即可进入本机会话列表，打开页面本身不应启动外部程序。用 `PATH=/usr/bin:/bin:/usr/sbin:/sbin` 运行 `main_window_layout_test connectorHasIndependentDesktopEntry`，检查主窗口截图。旧页面显示两段说明、模式下拉框、空路径和文件选择器。用户现场点击后提示选择可执行文件。

本机终端可以找到 `~/.real/.bin/node/bin/codex`。原有用户目录候选 `~/.local/bin/codex` 是失效的符号链接，精简环境中也没有命中系统候选。旧页面只在构造时查找，随后直接将空输入框传给启动校验。精简环境模拟图形界面与终端的差异，未读取用户正在使用的进程环境。

## 修改

- 首屏保留本机 Codex、连接和高级设置。手选程序、接入后台及可选套接字收进设置。连接期间禁用重复操作，失败后恢复。共享仍需逐会话确认。
- 路径为空时每次按连接都重新检测。保留原有搜索优先级，补充 macOS 用户安装目录和 Node 版本目录。只检查候选文件，保留启动器所在目录在子进程 PATH 首位，不加载用户 shell 脚本。
- 未找到程序时，留在当前页提示重试。清空手填路径即可恢复自动模式。自定义目录不在候选或 PATH 中时仍可手动指定。

## 验证

复用 `.cache/mac-local-history-20261209/build/bin/`。以下为该目录内的构建产物及 SHA-256。

| 文件 | SHA-256 |
| --- | --- |
| MaiChat.app/Contents/MacOS/MaiChat | `3bd43d90854c1cae2f5d5c13391de24a889138ba52cd291b66d469d1a6407233` |
| main_window_layout_test | `df3aa44857424bcb7a80a58460171aef9b2ae417b2071a141503e79201ccbba8` |
| host_codex_connector_test | `40335dd4908d3e4a9f52c7c65f6b47a5ddc3a4c401a4142f2ce485afbfa55cd1` |

- 正常构建的 MaiChat.app 以 Cocoa 运行 `--smoke` 退出 0。主窗口测试用隔离账号和外部夹具，Cocoa 100% 及 offscreen 100% / 150% 均能不展开设置直接连接，覆盖共享确认、并发、审批、停止及登出。检查首屏、设置、未安装、审批画面。导航回归 17 项通过，含初始化和清理。
- 以临时 HOME 和精简 PATH 运行主窗口测试，设置 `MAICHAT_CONNECTOR_TEST_MISSING=1` 和 `MAICHAT_CONNECTOR_TEST_FIXTURE`。首次检测为空，添加临时程序链接后，原页重试成功。无夹具分支验证设置折叠、套接字保留、无效路径报错与清空恢复。
- 将终端解析出的绝对路径传给 `MAICHAT_EXPECT_HOST_CLI`，精简 PATH 下 `discoverInstalledCli` 命中同一文件。另以临时 HOME 验证八种用户目录及 PATH 优先。已安装 CLI 用 `run_host_codex_loopback.py` 及临时 CODEX_HOME 跑精简 PATH 启动、常规启动、已有后台和并发，均通过。

截图与日志在 `.cache/connector-ui-1215/` 留作两端对照。未调用线上模型，未替换已安装应用，未重新发布。Windows 另验。
