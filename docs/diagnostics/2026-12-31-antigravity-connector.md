# 桌面连接器接入 Google Antigravity

2026-12-31，Windows 11 x64，MSVC 2022、Qt 6.12 Release。基于 main 的 63d4d606e（7.1.25）增量构建，产品变更与本记录同一提交。

## 操作和预期

1. 用干净的本机用户目录打开「连接器」。原版仅提供 Codex，新增入口的测试在原版因找不到 antigravityConnect 失败。改动后可分别选 Codex 或 Google Antigravity。
2. 没有 agy 时显示「下载并安装官方 CLI」和「选择已有安装…」。点下载后在后台校验对应平台的 SHA-256，再将可执行文件放到应用本地目录。错误文件不应变成可执行安装。返回或取消不应继续发布安装。
3. 已有 agy 时应优先使用本机安装并隐藏下载按钮。选可信项目目录创建会话，按需使用 Google 登录。断开再选已有会话，恢复历史。只有明确勾选才共享，断开应撤销共享。
4. 验证文本流、工具状态、拒绝审批、停止和跨会话事件过滤。回到 Codex，检查原有登录、会话操作及图片预览。

## 证据和边界

- 在本任务独立构建目录中复用 7.1.25 未变对象和依赖，运行 main_window_layout_test 的 connectorHasIndependentDesktopEntry、antigravitySetup、antigravityProtocol、connectorImageUsesImPreview。常规回归通过，连接器在 150% 缩放下通过。协议、授权发布与撤销使用本地测试进程和同步夹具。
- 独立下载 Google Windows x64 CLI 1.6.2，332987400 字节，SHA-256 为 3f01a04dff7563f0d88090016de55a3efcbc30fce91b129b0e74565474eb1054，Authenticode 检查有效。Qt 在空白配置下启动真实程序，完成 ACP 1 握手，收到 -32000，显示「使用 Google 登录」，取消退出。
- 点击按钮联网测试遇到慢速下载，未在测试时限内完成。额外的本机测试构建仅替换传输函数，回放上面的官方原件，从按钮经过原有校验、安装、启动到登录提示均通过。未把替换函数编入产品。截图和测试日志在本机 .cache/agy31 的 reg4、zoom1、real3、fetchCached 目录中。
- Windows 暂存版 maichat.exe 和 ZIP 解压版均在独立用户目录下通过 --smoke（进程 48620、62180），检查 38 个二进制文件和 504 项 PE 导入。没有覆盖用户安装、发布或变更版本号。
- 未使用真实 Google 账号完成授权或模型推理，未进行跨设备在线联调、Windows ARM64 和 macOS 实机验证。远端发起新建仍使用 Codex，Google 会话由本机创建后选择共享。
