# Google 会话右上角设置

Windows，2027-01-01。依次进入连接器、Google Antigravity、打开本机会话，在空闲时点击右上角「…」。预期能按 CLI 提供的选项切换主模型、思考强度和工作模式，有单独的时光胶囊。切换应等待确认，失败保留原选项。CLI 没有对应能力时不展示虚假选项。切换和关闭会话不影响 Codex。

## 复现与实现

2027-01-01 22:20 至 22:30（UTC+8），Windows 11 x64，Qt 6.12.0，MSVC 2022。基线 e9f594226。用测试 CLI 向原版桌面界面返回 model、thought_level 和 mode，antigravitySetup 在检查 more->isEnabled() 时失败。Google 数据源此前未解析配置或发布模型能力，也不在本地时光胶囊的范围内，共用菜单没有可用操作。

复用会话的模型状态与选择命令。按 ACP configOptions 快照更新，兼容旧版 models 和 modes。工作模式仅允许本机用户选择 CLI 已提供的选项，独立于 Codex 权限。请求等待回执，拒绝后保留有效选择。会话恢复按 CLI 重新给出的能力显示。隐藏持续等待的用量占位。时光胶囊按账号、后端和会话存放对话文本，跳过思考和工具内容，同一文本按说话人和出现顺序去重，移除会话时删除对应记录。

## 验证

沿用 .cache/agy31/build 增量构建，复用 7.1.28 依赖和 Ninja 构建规则，未重新配置整套 CMake。windeployqt 后检查 38 个二进制、504 个 PE 导入及 Qt 插件。build/fileStage 与 fileUnzip 的 maichat.exe SHA-256 均为 628ca20367cfcdb22b501e7dfbfed91c72cafab9573d3d08b8667933716a7593。两处裸 PATH --smoke 进程 59384、64064 退出码均为 0，无缺 DLL 弹窗。未替换用户安装版或运行实例。

Windows 隔离桌面中使用实际 Qt 窗口和测试 ACP 子进程。antigravitySetup、antigravityProtocol、connectorHasIndependentDesktopEntry 连续 3 轮通过，覆盖切换、拒绝、旧版恢复、胶囊回填和与 Codex 并存。另 20 项菜单、引用与连接器回归通过，均不计测试初始化和清理。复测时测试定位当前可见的 Google 页，并等待模式通知后的可用状态，避免选中隐藏的 Codex 页或点击尚未启用的控件。基线失败记录、通过记录及设置截图保留在本机构建缓存 .cache/agy31/agSettingsEvidence，供界面对照。截图中模型名来自测试数据。没有登录真实 Google 账号，未在 macOS 上执行。
