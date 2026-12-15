# Windows 连接器欢迎页与 WindowsApps 定位回归

2026-12-15 10:56–11:02，Windows 11 x64，MSVC 14.44、Qt 6.12.0，Release，假客户端与本地预览构建开关均关闭。基线 `376d53010cbb2d17d1f26dbb98a857a21d34baf4`，修复 `3bf35496775d87f1206ebf05227b26cf8db936ca`，子仓 `7477da95f`。复用 .cache/r311/build-msvc，保留既有 Qt 键盘补丁。

## 复现与修复

系统注册了 OpenAI.Codex_2p2nqsd0c76g0，版本 26.1209.2433.0。当前 PATH 未配置该应用的资源目录，where.exe codex.exe 无匹配。MAICHAT_EXPECT_HOST_CLI 设为注册目录下 app/resources/codex.exe 的实际绝对路径。基线 discoverInstalledCli 和新增的 windowsStoreDiscovery 均失败，直接链接同源库调用 locate() 也返回空。只给隔离测试进程加上该目录，原定位测试通过。

原 Windows 分支只找 PATH 和 npm。修复保留手填路径优先级，在既有候选都未命中时用 FindPackagesByPackageFamily 查询当前用户注册的主包，再用 GetPackagePathByFullName 取得目录并验证 CLI 是可执行文件。版本与盘符均从系统取得。

## 验证

- 修复后原始 PATH 下两个定位用例均通过，定位结果与 WindowsApps 实际文件一致。新回归只在测试进程内临时替换 PATH 并恢复，验证空目录、npm 优先于注册包、直接程序优先于 npm。全程未启动真实 CLI 或改动用户和系统环境。
- main_window_layout_test 的 connectorHasIndependentDesktopEntry 分别以 MAICHAT_CONNECTOR_ZOOM 为 100、150 运行。默认分支通过，展开后选中后台模式可见套接字输入框，收起再展开保留测试值，无效路径提示可清除。MAICHAT_CONNECTOR_TEST_FIXTURE 指向同次构建的 host_codex_connector_test.exe，两档显式连接隔离夹具均通过。四种组合修复前后均通过。已查看两档首屏及展开截图，控件无裁切，修复前后对应 PNG 哈希一致。
- 正常构建和部署依赖检查通过。日志、截图和哈希保存在 .cache/win-connector-welcome-1215。修复后 maichat.exe SHA-256 为 37ee813328740d4489584d71a974bc9c3394fb3b901384e7f5359b09cae9a049，host_codex_connector_test.exe 为 5981371b9688fb7679cd75980c26882e2fba0163b164a47ced2458fa4b5c70fe。界面验证使用 Qt offscreen，未使用用户账号，未测试实际后台连接或 ARM64，未发包。
