# Mac 主窗口全屏顶栏

2026-12-29 20:04–20:10，北京时间，macOS 27.2，arm64，Qt 6.12.0。基线 `b8779f408`，修复 `7dca91917`。

## 复现与定位

从正常窗口进入系统全屏，打开通讯录，再切换消息页。参照用户标记的 Windows 窗口顶部整条浅灰标题区，导航头像和业务内容应从它下面开始。退出全屏后由 macOS 保留原生标题栏和窗口按钮。现场屏幕宽 1512 点、比例 2，现装窗口高度 949 点，与用户提供的 3024 × 1898 截图一致。

原实现仅在 Windows 创建 36 逻辑像素高的 windowTopInset。macOS 全屏时系统收起原生标题栏，导航和内容就从第 0 行开始。消息页的 44 点工具栏仅属于消息页，通讯录没有对应控件。原生 Cocoa 和 offscreen 在修复前运行同一条顶栏断言，实际内容起点均为 0，预期为 36。

## 修复与核对

在主窗口的纵向根布局复用顶栏，置于共享提示、导航和所有业务页之上。Mac 仅在系统全屏显示，默认高度 36 点，背景与导航栏相同。标题区域随界面缩放更新。窗口模式继续保留原生标题和按钮。Windows 沿用原有标题栏显隐、控制按钮和拖动处理。

- 复用 `.cache/mac-local-history-20261209/build/bin` 重编 main_window_layout_test 和 maichat。Cocoa 原生窗口 10/10，offscreen 150% 10/10、100% 6/6，含重复用例及初始化清理。覆盖全屏切换、顶部三点取色、两页布局、导航、联系人、工作站、共享提示。查看 3024 × 1898 全屏原生窗口截图，确认浅灰带横贯页面，消息和通讯录内容下移，退出全屏恢复。使用隔离主目录及模拟联系人，已向用户回传两张截图。
- 开发程序 `MaiChat.app/Contents/MacOS/MaiChat` SHA-256 为 `6cbb15eaba4fc780f7d4f07dfeb0657e2acff70d0cee65b7d371d8afd25b9679`。MaiIM 和腾讯 IM 配置分别运行 --smoke 均成功。现装 `/Applications/MaiChat.app` 保持 7.1.21，PID 67687 于 16:08:20 启动。未替换安装或发布。本次未在 Windows 实机运行。

## Windows 标题栏回归补测

2026-12-29 20:15–20:16，Windows 11 x64 Qt 6.12 Release 协作者回报。原始 `7dca91917` 和旧版 `0d66aefee` 在进入创作中心后均无法定位更多按钮。CreatorSurface 创建时使用 `agentMoreActions`，ConversationSourceView 随即将按钮命名为 `conversationSourceMore`。原测试在检查按钮位置前就已失败。

- `f9bf8e7a9` 仅更正 MainWindowLayoutTest 中这一处查找名。已逐字节核对，从 `7dca91917` 只替换该字符串即可得到当前测试文件，产品源码无差异。
- Windows 端用单字符串修正副本链接原产品库，100% 和 150% 的标题区及页面按钮测试各 4/4。原始构建的原生窗口操作测试各 3/3，覆盖最大化、拖动、缩放及客户区。统计含初始化和清理。已发送正式增量供 Windows 核对。
- Mac 重编 main_window_layout_test 与 conversation_source_view_test。Cocoa 主窗口全屏用例通过，Windows 专属标题控件用例按平台跳过。Cocoa 更多按钮用例通过，offscreen 会话视图全套 59/59。未安装或发布。
