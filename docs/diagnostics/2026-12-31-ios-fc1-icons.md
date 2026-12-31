# iOS 工作站文件卡片图标与行号

2026-12-31 上海 23:26 起，main 68d693d71。复现入口为 iPhone 14 Pro Max 模拟器中的 MaiChat，使用本地授权样本从好友进入工作站、FC1 会话。

预期六张卡片独立折叠，文件名后按动作显示绿加、蓝铅笔、红减、紫右箭头。修改显示增删数，失败与拒绝保留状态，不显示成功标记。旁白保留文件名、动作、计数和展开状态。点击整行展开新增与修改，首次读取修改失败，收起再点应重试。检查新消息到达后两卡仍展开，左右拖动长行后能看到末尾和开头。收起后打开删除与改名，检查原文、截断、前后路径。上下文同时保留旧新行号，删除仅旧行号、新增仅新行号。整份新增、删除文件使用单列行号，不解析原文里的补丁符号。

调整文件工具的呈现、行号模型和横滚时的返回手势优先级。沿用详情读取、消息身份和分页，退出会话仍取消在途读取。普通附件不加入此视图。键盘、旋转与前后台切换不改变文件语义。

## 对照和实现

- 在 68d693d71 运行旧版，六个文件显示为文字列表，改名按钮也报告 +2 −1。加入仅修改显示统计的 UI 断言后，旧版在该断言失败。旧版测试结束后诊断收集停滞，终止了本次收集，保留模拟器直接截图。同步主线 d6ecc1350 后，新行号断言在旧模型上因缺少 oldNumber 与 newNumber 无法编译。
- 修改与改名原先只保留每行的一侧坐标。解析时现同时保留旧、新行号，跨块重新取起始值。单列投影仍可取 number。新增和删除文件不按补丁处理。标题沿用整行按钮，动作符号对应旁白文字，成功修改才显示统计。详情在同一边框内横滚，沿用后台解析和每页最多 120 行。
- 模拟器使用项目现有 VoiceSim 工作区及本机缓存的模拟器 WebRTC。由于该框架的 modulemap 与原预编译缓存大小不同，仅本次测试传入 SWIFT_ENABLE_EXPLICIT_MODULES=NO，未修改工程配置、清空公共缓存或改动签名。

## macOS 同源回归

在 d6ecc1350 复用 .cache/mac-local-history-20261209/build 构建 Release 目标 main_window_layout_test，SHA-256 为 608083be4db647857e1de99a4a6e54b756b7f316f3bd0c6552951e3f347d41bd。使用 Qt offscreen 和 MAICHAT_STUDIO_CAPTURE 运行 studioFileLayout、studioFileCards、studioFileSnapshotOnReopen，3 项通过，连同初始化和清理共 5 项。人工查看宽窄截图、四类动作及重新进入后的工作站截图。未改 Qt 源码，未替换桌面应用，未在已安装版本上做交互测试。

## iOS 验收

2026-12-31 23:45 至 23:47，主线 1668928ca 加本记录同一提交的改动。macOS 27.2、Xcode 27.1、iPhone 14 Pro Max 模拟器 iOS 26.5，应用 com.kongshang.maichat，Debug 7.1.4 (302)。录屏时应用进程 69924，构建目录与模拟器安装目录的 MaiChat.debug.dylib SHA-256 均为 4379580fb261e0bc36c42d201f1cca27e51788190376ec2ed8c13f5515b4e9f0。

- MaiChatCoreTests 中 testFC1PreservesSourceHunksAndIndependentRows、testLegacyHTMLAttachmentDigest 两项通过。覆盖不同偏移的补丁块、带符号及空行的原文、工具独立投影和旧附件摘要。
- 首次双向横滚录屏发现代码区左滑后向右滑会退出会话。testStudioFileChanges 在检查展开状态时只找到工作站目录。ChatNavigationController 中全屏返回优先于内部滚动视图，现在触点落在已有水平偏移的可滚动内容时让内层先处理。其余区域及行首沿用原手势。
- testStudioFileChanges 浅色和深色各通过一次。人工查看录屏和截图，确认整行开合、失败重试、同时展开、新消息保留展开、长行横滚至末尾再滑回、删除截断、改名路径及正常返回。检查无障碍按钮标签和状态，未实听 VoiceOver。
- testStudioFileSharesStaySeparateFromChanges、testIMBarsAlignAcrossInteractiveBackAndKeepDraft 均通过。前者检查普通文件、同名文件、旧 HTML 与变更记录分开，后者验证普通 IM 交互式返回及草稿。
- 仅使用模拟器竖屏和本地授权会话样本，未测真机、横屏、前后台切换或在线跨端同步。未安装到用户设备、未发布。

[旧版](assets/ios-fc1-20261231/before.png) · [折叠](assets/ios-fc1-20261231/collapsed.png) · [修改和新增](assets/ios-fc1-20261231/expanded.png) · [横滚](assets/ios-fc1-20261231/scroll.png) · [删除和改名](assets/ios-fc1-20261231/rename.png) · [附件](assets/ios-fc1-20261231/shares.png) · [深色](assets/ios-fc1-20261231/dark.png) · [Mac 离屏](assets/ios-fc1-20261231/mac.png)
