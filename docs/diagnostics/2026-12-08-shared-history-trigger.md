# 共用上滚历史触发器

2026-12-08。用户要求 PC/iOS/Android 移除“加载更早消息”按钮，阅读时自动补页，并避免 UI 线程耗时工作。`ConversationHistoryTrigger` 是 Qt 普通 IM、本地创作中心、远端创作中心的同一触发策略；数据源/后台读取由各宿主适配器负责。

## 接口

构造参数为 QAbstractScrollArea、QObject owner、available/load/cancel 三个回调；对象由 owner 管理。available 只读取当前 authoritative hasMore/loading 状态；load 只安排异步读页，cancel 中止宿主尚未完成的预取。触发器不读库、不解析 Markdown、不访问模型。

向上 wheel/pixel scroll 或 scrollbar 上行动作，在距顶部一屏或 160px 以内排队触发。布局、rangeChanged、程序 setValue 本身不加载。按住滑块不加载；只有完成上拖才在松手后继续，向下拖到顶部一屏范围和无移动松手都不加载。每次排队捕获触发器代际；页面切换/重建必须调用 reset，防止 A→B→A 接纳旧手势。reset 仅取消排队回调，数据请求自身的取消/身份核验仍由宿主负责。

Windows 端检查最初附件时指出 sliderReleased 无条件 queue 的真实边界，正式源已补 up-only 控制。`ConversationHistoryTriggerTest` 用未 show 的 Qt 控件和 offscreen 平台验证：程序定位/上滚/下滚、available=false、thumb-down-release、no-movement、held-thumb、替换页面丢弃排队，三槽+init/cleanup 5/0、零 skip。没有抢占桌面，没有把该逻辑测试当作 Cocoa/Windows 原生手势验收。

普通 IM 适配和独立后台 SQL 仍在 Mac 本任务 WIP；Windows 本地/远端 Creator 适配由 house-maichat 唯一负责，先消费此小提交以删除重复 wheel/阈值实现。它不包含尚未完成的 Creator 后台读取或新消息 UI 迁移，也不替换用户 App。
