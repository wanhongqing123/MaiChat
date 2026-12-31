# 桌面连接器只在侧栏新建会话

2027-01-01 Windows 11，基线 8f53fd9dd。在首页连接 Google 或 Codex 后，左侧分组加号和右侧卡片都可打开工作目录选择器。原始截图见本机 .cache/agy31/regDirectFinal/found.png。

预期连接前分组加号置灰，点击卡片连接。连接成功后保留绿勾，卡片主按钮变成“断开连接”。点击已连接分组的加号才选择目录，取消选择不创建会话。单独断开时保留另一连接，防止丢失草稿及运行中的任务。

## 定位与修改

旧分组加号通过 click 转发到首页按钮，已连接时首页也执行创建。regEntryRed 的两项入口断言均得到“＋ 新建会话”。现将选目录和创建逻辑单独绑定到加号，未连接时加号禁用。首页已连接时显示浅灰色“断开连接”，复用原有任务与草稿保护。Google 未连接时仍可从菜单选择已有安装或查看服务条款。原有远端设备入口保持不变。

## Windows 验证

2027-01-01 07:12，独立目录复用 7.1.26 依赖，MSVC 2022、Qt 6.12 Release，基于 8f53fd9dd 加本次修改。regEntry1、regEntry1hi 中 connectorHasIndependentDesktopEntry 分别覆盖 100% 和 150% 应用缩放。同时运行 antigravitySetup、antigravityProtocol、connectorImageUsesImPreview。两轮全部通过。使用隔离桌面和 CLI 测试进程，覆盖两侧按钮状态、目录选择与取消、Google 创建和历史恢复、两侧草稿阻止断开、相互独立断开和远端目录操作。未使用真实 Google 账号或测试线上对话。Mac 另验。

本机 .cache/agy31 下保留 regEntry1、regEntry1hi 测试输出和截图用于界面复核。bin/agy_final_test.exe SHA-256 为 A15DD4D99CB0AE662457D93DA86CBE827604CC85F20C366BBCCA996B0D61A68C。entryPack.log 记录 38 个二进制、504 个 PE 导入和 Qt 插件验证通过。复用 fileStage 与 fileUnzip 的 maichat.exe，SHA-256 均为 D6F062122032FE585AC56536EAF95F6B3289B14AF404531C46E700A2A2869F6C。两个 --smoke 进程 57788、63188 加载各自目录的 WebRTC，均以 0 退出。未替换现装程序。
