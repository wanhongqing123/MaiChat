# Google Antigravity 连接与新建分开

2027-01-01 Windows 11，基线 2fcdb01f9。点击 Google 卡片，原来先显示 CLI 路径、名称、工作目录和单独登录页，官方 CLI 实测截图见 .cache/agy31/realGroupsFinal/login.png。

预期在连接器首页完成安装、连接与取消。已有登录时直接就绪，需要登录时交给官方 CLI，连接本身不创建会话。点击加号只选择工作目录，默认以文件夹命名，历史会话沿用已保存的目录。断开和取消不影响 Codex，跨设备共享仍需主动开启。

## 原因与处理

旧 AntigravityPanel 把工作目录、名称和授权都放在启动 ACP 会话之前，只有尝试打开会话后才能发现需要登录。旧版界面断言在 zoomDirectRed 中复现失败。改为在首页按钮触发官方 CLI 的 login --status，返回 1 才启动 login，授权后复核状态。通过后仅更新连接状态。加号打开目录选择器，目录名作为默认会话名。此前表单中的按会话共享选项移到该会话的菜单，恢复时不继承。登录进程的输出不落盘。回归中发现取消时 QProcess 被过早销毁，改为先断开回调，异步退出后释放。

## 验证

2027-01-01 06:40，独立 Windows x64 Release，MSVC 2022，Qt 6.12。复用 7.1.26 依赖及构建缓存。regDirectFinal、regDirectFinalhi 的 connectorHasIndependentDesktopEntry 分别按 100% 和 150% 应用缩放验证，同时运行 connectorImageUsesImPreview、antigravitySetup、antigravityProtocol，两轮均通过，无跳过或警告。模拟进程覆盖未登录、取消、失败、授权后复核、已登录跳过登录、取消目录、空目录列表、创建、跨设备主动共享、断开及恢复、两种连接共存。realDirect2 用校验通过的官方 1.6.2 Windows CLI 检查登录状态，空白配置下另行实测返回 1。未使用真实账号授权、调用付费模型或进行跨设备实机联调。本次未重跑应用内完整网络下载。macOS 另验。

本机证据位于 .cache/agy31 对应测试目录及 directPackFinal.log。agy_final_test.exe SHA-256 为 71AEAC890D87864F026622CCCF533A0BF1FC0590F14EC0ADF3919E4E0D131612。复用已有的 fileStage 与 fileUnzip 运行目录，两个 maichat.exe SHA-256 均为 EB5AC5AB47DFE6E02D823F287C9FD4ADBEBFFFB5B2FC4CA27C503E5D460E9A34。运行时验证 38 个二进制、504 个 PE 导入和 Qt 插件通过。启动自检进程 23844、58776 均加载各自的 WebRTC 并返回 0。未变更用户现装和版本号。
