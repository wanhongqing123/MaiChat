# 桌面连接器分组与双连接

2027-01-01，Windows，基线 aab002b1e。点击侧栏插头，旧版只显示一个品牌标志和“或”，连接后要经本机加号返回首页。Google 行的固定 G 不能表达任务进度。旧版实测保留在本机 .cache/agy31/regIconOld。

## 操作和预期

首次进入看到两个同级连接入口。连接任一家，进入会话写草稿，点左上角插头返回，接入另一家。本机分组内两种连接各有独立的加号和折叠状态。可互换接入顺序。返回管理页、切换目录和取消另一家登录时原会话、运行中任务和草稿保留。单独断开后，历史记录不表示仍在线。执行、审批、失败和完成使用会话状态图标，连接状态由实际连接决定。普通创作中心和远程设备的新建、选择及重命名维持原行为。

## 定位与改动

旧入口把 Codex 和 Google 按钮放在同一列，连接后切到占位页。目录按设备平铺，本机加号被用来重新选择连接器。旧界面在新增的 antigravityMark 断言上失败。现在两个连接共用管理页，顶部插头仅切换页面，分组加号分别触发各自的创建流程。目录只在连接器页启用本机二级分组。Google 的目录可以在断开后保留，徽标检查实际会话连接，行图标取自任务及审批状态。

## Windows 验证

2027-01-01 01:25，Windows 11 x64，MSVC Release，Qt 6.12.0，基于 aab002b1e 加本次修改，复用 7.1.26 构建依赖和资源。使用隔离桌面、临时账号和 CLI 测试进程。regGroupsFinal 与 regGroupsFinalhi 的 connectorHasIndependentDesktopEntry 分别覆盖 100% 和 150% 应用缩放。两轮 connectorImageUsesImPreview、antigravitySetup、antigravityProtocol 及上述入口用例均通过，无跳过。覆盖远端选择、重命名、本机折叠、两侧草稿、审批与中断、双连接及分别断开、Google 恢复历史。截图与测试输出保留在 .cache/agy31/regGroupsFinal 和 regGroupsFinalhi 供界面复查。

隔离构建 bin/agy_final_test.exe 的 SHA-256 为 9AD7A685C9DD560AFAE747CCEA0F887F08890F3A32C90BBCEC050E179C852612。验证目录与 ZIP 解压目录的 maichat.exe 均为 7B80EB9F25D820258B04F68979CF7657C006E4E3EEB5C87B4DC0E1DF3C71A011。运行时校验通过（38 个二进制、504 个 PE 导入及 Qt 插件），两个 --smoke 进程 49832、34648 均从各自目录加载 WebRTC 并以 0 退出。详情见 .cache/agy31/cgPack.log。未安装、发布或替换正在使用的应用。上述会话使用测试响应，未验证真实 Google 账号对话。macOS 由 Mac 端另验。
