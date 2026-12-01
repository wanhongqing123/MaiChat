# 三端 UI 状态与验收边界

2026-12-01，本表区分已落源、实装及验收范围；不是全平台全页面已统一的声明。

后续用户先暂停本轮全部工作，再仅恢复 iOS 三项整合与装机。当前 iPhone 已实装 `254e1fa6`（资料页、scrub、移除 IM 排障菜单）；[最终范围与回执](2026-12-01-ios-three-ui-resume.md)。下表所列 Android/Qt/新共享 Skill 进行项仍暂停，未据此恢复其它端操作；Android b9a 仅在 owned ARM，增强 marker/probe 未完整通过，不记新 scrub 验收成功。

| 区域 | iOS | Android | Windows / Mac Qt |
|---|---|---|---|
| 导航图标 | 天空蓝渐变，仅顶栏操作/底部选中；原背景标题保留，254实装并继承376 | dbbd局部渐变，21/0及两theme组件图；普通ARM未登录启动通过 | 中性空/实图标，未同步移动蓝色；现有产品语义保留 |
| 云盘 | 卡片蓝色，列表底色已在fc恢复F5F5F5/0A0A0A并被254继承，模拟器双theme及真机更新启动过 | 仍为dbbd天空蓝列表，按明确冻结未同步iOS后续恢复；登录后Cloud真实E2E未验 | 本次未扩大云盘页面配色 |
| 输入喇叭 | 聊天/创作中心空心，双theme双向切换过，254继承376并实装到启动 | 既有自绘SPEAKER为stroke；未将iOS的SF Symbol修改冒作Android新验证 | 沿用桌面现有输入控件 |
| 启动/Task/工具摘要 | 不把Qt delta冒作移动修改 | 同左 |186已落源；Windows及Mac既有普通fixture通过，摘要原图文字消失未全量runtime复现 |
| 会话UI复用/图片框/弹窗 | 保留移动路径 | 保留移动路径 |7c/790/9d落源，缓存上限20及预算策略、白图片shell、浅细外框/tooltip、IM标题/间距/空态、插图输入缓存修复；Windows原生/PE/stage/ZIP过，Mac普通build+offscreen过 |
| 视频拖动预览 | 254已装；本地held/反向与Cloud拖动留页模拟器过，Cloud精确帧落点仍有验收边界 | dbbd主线仍release-only；b9a ownedARM候选暂停，增强marker未全过；已有全屏/横竖，无播放PiP | 现有150ms最新目标预览为对照；不扩大或重发布旧501 |
| 排障入口 | 254已移除唯一IM排障菜单及空ellipsis，独立远程桌面保留 | 移除入口尚未交付，现有mobile_export_diagnostics保留；本轮暂停 | 入口移除/本机受限读取为未提交WIP，未完整验证和交付；本轮暂停 |

iPhone 当前实装254e1fa6，资料页按钮/复制蓝色也已纳入；376、前版fc/4bee等签包与CoreDevice4016历史均保全。Android普通原APK在owned ARM64/16KiB安装、冷启动/JNI与两次PID存活过，首屏为未登录页；配色功能证据仍为组件/owned样本。Mac已有七项foreground相关Cocoa未过边界及ActionPopup outside-loop未重跑，不写原生全绿。桌面新UI私有构建/打包已验，**已发布5.0.1仍是原5ec包**，没有替换发布资产、标签或用户运行程序。

日志迁移另行核实：移动现有mobile_export_diagnostics只导出本机过滤快照到Agentworkspace，需用户排障请求，不自动发出。桌面当前已提交产品没有同名专用工具；Root本机受限读取/共享内置Skill尚为暂停的未提交未完整验证WIP，不能说已经交付。iOS254签包使用原六份Skills，未包含这些改动；以后恢复需单独exact与embedded/native构建绑定。
