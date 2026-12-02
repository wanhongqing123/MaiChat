# 远程桌面提示尺寸与会话分栏边界

2026-12-02，在 macOS 27.2、Qt 6.12 Cocoa 的普通 MainWindow 组件中，用自有 FakeRemoteIMClient 会话复现。源码基线为 `0e02207c9`。用户第二张图圈出顶部滚动项与右侧交界，先处理会话栏右侧竖线，随后在顶部工具栏与列表之间补同色1px横线。

打开消息页，将鼠标放在右上角远程桌面按钮上，预期显示紧凑的辅助提示。原提示继承16px字号，在2×屏幕上捕获为652×114物理像素，对应326×57逻辑像素。

Qt 的 `QTipLabel` 在构造时将 `PM_ToolTipLabelFrameWidth` 加到所有方向的文字 margin。样式实现又将左侧 CSS padding 计入该指标，原先8px水平 padding 会额外放大垂直留白。现在主窗口提示采用 metadata 字号及2px/1px CSS padding，实际统一 margin 为3px。标准字号提示变为234×27逻辑像素，2×截图为468×54。保留完整提示文本，字号和几何缩放继续跟随既有偏好。

原会话分栏的 QSplitter handle 为透明色，两侧分别为近白和白色。只给 `contentSplitter` 的水平手柄绘制已有 `#dedede` 分隔色，保持1px可见线和Qt扩展的拖动命中区。输入区等其他分隔手柄沿用原样式。

顶部加号工具栏与列表另加 `conversationHeaderDivider`，固定1px高度，颜色为同一 `#dedede`。四个缩放档均检查横线和竖线的实际像素。包含好友按钮和导航的同源 Mac 定点21通过、0失败。

既有 hover 和拖动用例增加字体、最大留白和分隔线像素检查。旧实现为6通过、8失败。修复后在0.8、1.0、1.5和2.0倍率及对应字号组合下共14通过、0失败，包含两个分隔器的真实拖动操作。开发者查看了标准字号提示和主窗口分隔线截图，未发起远程桌面请求。

Windows 消费主窗口局部样式后，三个提示尺寸用例仍失败，原生 QTipLabel 的 margin 恒为10。Qt 在该平台构造提示窗口时先读取全局 QToolTip 样式，再继承所属主窗口样式。全局默认因此也同步为2px/1px padding，主窗口继续按偏好提供 metadata 字号。Mac 同一用例组复验14通过、0失败。合并好友按钮和设备圆点提交后的 Mac 定点21通过、0失败。

原始截图、红绿日志在 `.cache/desktop-hover-divider-20261202/`。修改复用现有Release构建目录，已构建普通 `maichat` 和测试目标。公开5.0.3对应此前冻结源码。
## Windows 同源回归

2026-12-02，在 Windows 11／Qt 6.12 windows QPA 上复用 `.cache/r311/build-msvc`，按源码 `0b2ad8b170a1db95a76955d227d8c9c1b05c9599` 运行同一组 `remoteHoverTooltipUsesLightOutline` 和 `compactSplittersKeepDragTargets`，14 通过、0 失败。测试通过项目 Windows 包装脚本进入，使用自有好友窗口，未触发真实远程桌面请求。

上一版 `6d44f27a` 的同组结果为 11／3：small、standard、large 三档高度断言失败，Windows `QTipLabel::margin()` 均为 10。该初始失败记录保留。本次四档均降为 3：

| 档位 | 字号 | 原提示尺寸 | 修复后尺寸 |
| --- | ---: | --- | --- |
| small | 8px | 172×37 | 158×23 |
| standard | 12px | 246×42 | 232×28 |
| large | 20px | 394×54 | 380×40 |
| extraLarge | 30px | 576×69 | 562×55 |

尺寸为逻辑像素。已查看标准字号的实际控件截图；两个分隔器各倍率的像素及拖动检查均通过。测试可执行文件 SHA256 为 `b1c7f10013f140aa34f62f38e354d073e6c233a89f6eadb48d9501c20daf644e`。原失败位于 `.cache/profile-presence-20261202/windows-peer/`，本次源码冻结、构建／运行回执和四档截图位于 `windows-peer-0b/`。这份回执没有修改产品实现或公开 5.0.3 资产。
