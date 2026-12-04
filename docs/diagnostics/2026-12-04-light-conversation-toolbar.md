# 普通 IM 顶部工具栏浅色修订

5.0.5 发布后，用户用普通 IM 与创作中心截图明确要求顶部灰色再淡些、接近下面列表浅色。将 conversationToolbar 从 #dedede 改为现有视觉语言的 #f5f5f5，与白色列表仅差10级、选中行 #f0f0f0仅差5级。#dedede细分隔线及标题高度/对齐均保留，创作中心布局未改。

此前深色修订的“至少30/18级对比”像素阈值已被本次明确浅色要求取代，现有 conversationSidebarUsesLighterBackground 同步精确浅色值和接近下方颜色的预期，没有新造平行测试。

2026-12-04，macOS27.2 arm64、Qt6.12 Cocoa，复用 .cache/remote-tool-cards-20261202/build。正常产品目标构建通过，原生定点3 passed/0 failed，已查看并发回自有联系人实际截图。正常产品登录--smoke退出0，未替换用户运行中的Mac App。

证据 .cache/ios-install-20261204/toolbar-light.png、toolbar-light-qa.json、toolbar-normal-smoke.json。临时profile已自动清理。本提交是发布后新的浅色修订，未改写已发布5.0.5资产。
