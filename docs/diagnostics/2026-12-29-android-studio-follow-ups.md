# Android 工作站连续追问和执行提示

2026-12-29 北京时间 12:34–12:48。Android 初查 38fb151f7，合入 Qt 提交 81b4da62e 后 Android 源码无变化。Android 修复 13cbdf776。所有输入均为本地合成数据。

## 复现与定位

进入已授权设备的会话，连续输入 A、B，在 B 之后接收 A 的回执、工具进度、步骤和最终答复。预期 A、B、A 的后续消息依次显示，最近列表以最后一条可见消息为准。仅发送时不显示执行提示，收到实际运行信号后显示当前阶段和任务总耗时。

修改前 lateAnswerFollowsSecondInput 实测顺序为 A、A 的答案、B。stepPreviewUsesCompletionTime 的预览停在 B，receiptShowsActivityUntilResult 找不到执行行。StudioDialog 按整轮渲染，StudioRecent 把步骤算在输入时间。StudioInbox 已保存状态，但界面只消费失败状态。创作中心有独立的执行行，使用公共 MessageActivityPresentation 和 ActivityBubbleView。

## 修复

- 新的 StudioTimeline 为聊天页、工具展开身份判断和预览提供同一排序。输入、附件、完整步骤和终态按展示时间稳定排序。同轮先按 seq 排步骤，再使用该轮排序后的时间，晚于终态的步骤在终态之前展示。仅完整分片记录完成时间。原始消息、持久化时间和 ID 不变。同轮连续工具遇到插入的追问时分开折叠。
- 复用创作中心的执行行。收到回执或 running 后计时，item 的 command、diff、tool 切换为工具阶段，approval 和 question 显示等待确认。重复相同阶段保留起点，总耗时从输入起算。按设备、会话和请求隔离，最新活动请求优先。终态、离线和授权更换后清理，历史回放不启动新计时。

## 验收边界

- Android 离线 Gradle 测试采用本次检出的源集及本地回环服务。工作站 42 项，创作中心、通用消息和活动计时 22 项，共 64 项全通过。核对修复前后截图。验证追问和晚到回复、分片乱序和重复、同时间的步骤与终态、工具折叠边界、附件、预览、切房间、授权更换和恢复。
- 只读 API 29 x86_64 模拟器上用不带 ARM JNI 的测试包执行 StudioStepRowsInstrumentedTest 四项和语音原件测试一项，5/5 通过。核对已安装测试 APK 的 SHA-256，应用 31bfa03e48fcfd6442a4ddf6f596dabc3c8a05802d7f5ba9427a6ad712f377ec，测试包 0499e07dd76ba8932512d905ff9ea4a2e77c4d9d52da5c2cbb639560e0bfda8f。结束后关闭本次只读实例。
- Windows 11 MSVC 2022 Qt 6.12.0 Release 在 81b4da62e 本地编译。保留既有 Qt 补丁，未改 Qt 源码。部署检查 38 个二进制文件、504 个 PE 导入和插件通过。隔离原生桌面 100% 和 150% 各 5/5，包含初始化、清理、studioInterleavesTurnsByMessageTime、studioSessionsUseOrdinaryComposer、studioMaiIMUsesInstalledRouteAndAck。主程序 SHA-256 8ff93d1af3f4d5adcf30a903bf48d0f892c9d7dc9c3abfec6a2c08dfc838c2cd，测试程序 a5e9cd7d967ad7c0f27efd3aed3fcc956020a420f2904ecf2799b93c074b081a。编译报告 MainWindow.cpp 第 547 行未使用返回值警告。
- 未验证 Android ARM 真机、iOS 或线上工作站，未部署、发布或替换用户现装。隔离工作目录保留测试日志、截图和交接增量供合并复核。
