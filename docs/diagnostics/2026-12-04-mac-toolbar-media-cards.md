# Mac 标题边界、媒体视口和工具卡整理

2026-12-03 至 12-04，macOS 27.2 arm64，Qt 6.12 Cocoa。基线为 main 746ee01c1，复用 `.cache/remote-tool-cards-20261202/build`。本提交负责共享 Qt 实现及 Mac 验证，Windows/Android 协作者仅消费同源变更。既有公开 5.0.4 资产未修改。

## 现场操作与预期

- 进入普通 IM，比较左侧「+」工具栏与右侧聊天标题底线，选中和切换会话。两条底线对齐，顶部和列表之间没有大块额外留白，工具栏与列表及选中行可区分。
- 进入创作中心，展开/折叠设备分组，切换本机/远端并调整界面字号。设备分组在左侧标题分隔线下方，两边标题区边界对齐。
- 展开长命令和短工具混合的调用组，收窄窗口。卡片使用同一内容列宽，标题、状态、展开按钮仍可见，分组/详情/审批逻辑保留。
- 打开透明及不透明图片，缩放/拖动/关闭，再播放本地自有视频并拖动窗口边缘。媒体视口到达完整窗口内容边界，没有外加白色壳和内缩。

## 原因和修复

普通 IM 左栏原本叠加 18 顶距、34 按钮和 14 spacing，底线约 66，而右标题约 44。改为独立固定标题容器及零外边距，合计高度与右标题一致。工具栏 #dedede、列表白色、选中行原底色，右标题底线也用 #dedede。

创作中心左侧原本从第一个设备卡开始，没有对应标题边界。增加与右侧总高 54 逻辑像素相同的空标题区和分隔线，设备组向下排列。本机、远端以及 live zoom 更新统一总高度，分隔线位于远端可选模型面板之前。

卡片的 Maximum 策略按标题自然宽度收窄。工具组及卡片改为 Expanding；标题使用可收缩的灵活槽。初次截图发现 Ignored 标题和单独 stretch 竞争导致标题宽度为零，已移除该独立 stretch，并补标题可见、非空和实际宽度断言。该问题的初次截图保留，未把初次几何通过作为体验完成。

图片原有白色 QSS 边框和 layout inset；视频原有浅色 border 和 surface inset。移除媒体外壳和 inset，图片保留透明底衬、源图、动画手势，视频保持原始 fit/letterbox、原生 resize 与 HUD 叠放。

## 实际验证

使用独立临时 profile，合成自有联系人/消息和仓库内无声视频，无付费模型请求，不替换用户正在运行的 App。

- MainWindow 定点 26 passed / 0 failed，包含四档字号及三种分隔器、图片透明底/原图预览/连续缩放与关闭。
- 增强选中会话底色后同源重跑标题与分隔器 15 passed / 0 failed，实际像素比较工具栏、选中行和列表。
- 工具卡标题修正后定点 3 passed / 0 failed，7 卡、1000/680 两宽，宽度/左边界一致并检查标题可见。已查看实际 Cocoa 截图。
- RemoteToolDetail 完整 39 passed / 0 failed。
- MaiFfplayVideoDialog 定点 5 passed / 0 failed，实际首帧、完整 surface、HUD 边界、用户 resize/切速和原生边缘拖动。

日志及小截图保留在 `.cache/desktop-toolbar-media-20261202/`，初次和修正后截图分别在 `images/`、`images-fixed/`。构建仍提示既有 libmp3lame 对象的 deployment target 警告，此记录不作为 macOS 14 真机兼容性证明。

桌面代码块复制与 iOS 后续改动独立提交。当前验收仅声明上述 Mac 范围，Windows 结果由该端按同源独立记录。


## 补充实际视频画面

2026-12-04 在相同正常目标构建上增加自有彩条素材（系统已有 ffmpeg lavfi 生成、无音轨、不加入产品依赖），实际运行 `windowedVideoFillsViewportAndKeepsUserSize` 3/0。已查看 `video-bright-full-viewport.png`，彩条直达内容视口边缘，resize 后仅保留原视频比例需要的黑边，无白框。新增可选 `MAICHAT_MEDIA_VIEWPORT_SOURCE` 和 `MAICHAT_MEDIA_VIEWPORT_IMAGE` 仅用于现有测试的自有素材及截图。

额外录制槽 `recordsOwnedPlayerInteractionEvidence` 本轮为 2/1，失败在 04-fullscreen 的前台/无遮挡条件（日志记录 false/false），采样主动拒绝，不作为完整全屏录屏通过。原失败日志、窗口态播放/暂停seek/菜单截图保留；窗口态定点随后独立通过，没有放宽前台条件。默认 `video-circle-61s.mp4` 的解码首帧本身为黑色，未把该素材的黑图误报为渲染失败。
