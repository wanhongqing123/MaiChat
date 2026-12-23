# MaiChat 移动端如何共用界面

2026-12-23 · 调研基线 `2e79bf137` · iOS 为交互与视觉基准

**建议先让两个客户端共用界面规则和验收用例，第一处对齐创作中心的模型菜单。如果要让一个页面真正只写一次，优先用 Compose Multiplatform 做单页验证。** 现阶段保留 SwiftUI 和 Android 原生宿主，继续由同一套进程内核心处理会话与工具。暂不整体迁移聊天页。

## 两处可以马上核对的差异

| 场景 | iOS 基准 | Android 当前实现 | 对齐后的验收 |
| --- | --- | --- | --- |
| 创作中心 → 更多 → 主模型 | 先选厂商，再按厂商列型号。浏览其他厂商时已确认的型号不变。远程桌面端会话按绑定的模型路由限制厂商 | 菜单直接把 GLM、DeepSeek、OpenAI 放入同一组，测试还要求三家同时出现 | DeepSeek 下只显示 `deepseek-flash`、`deepseek-v4-pro`。浏览后取消不提交，选择后收到所属设备确认才移动勾选 |
| 底栏 → 创作中心未读 | 消息为红点，创作中心显示未读数，超过 99 显示 99+ | 两个入口都画红点。横向边距 16 dp，iOS 为 12 pt | 用 0、1、99、100 四组数据检查未读样式、位置和读屏文本，校对两端图标中心与点击范围 |

代码依据见 iOS 的 [厂商与型号](../../MaiChat/ios/MaiChat/MaiChat/Assistant/AIAssistantModel.swift#L70)、[菜单](../../MaiChat/ios/MaiChat/MaiChat/Assistant/AIAssistantView.swift#L1827)、[底栏](../../MaiChat/ios/MaiChat/MaiChat/App/RootView.swift#L848)，以及 Android 的 [菜单](../../MaiChat/android/MaiChat/app/src/main/java/assistant/com/kongshang/maichat/AIAssistantActionMenu.java#L45)、[原有断言](../../MaiChat/android/MaiChat/app/src/test/java/com/kongshang/maichat/AIAssistantActionMenuTest.java#L139)、[底栏](../../MaiChat/android/MaiChat/app/src/main/java/app/com/kongshang/maichat/MainActivity.java#L1975)。以上是源码和测试结果，未做两台真机同屏测量。pt 和 dp 的数值差异只用于定位检查点。

## 现有资产与边界

- [Presentation](../../MaiChat/Presentation/README.md) 已经用 `typography.json`、`appearance.json` 维护文字、颜色、Markdown 间距等，脚本生成 Swift、Java 和 C++ 数据。可以在已有生成链里增加导航、列表、气泡和输入栏的尺寸与样式规则。避免把布局树、网络调用或权限判断写进 JSON。
- 主应用目录有 100 个受 Git 管理的 Swift 文件，59 个导入 SwiftUI，47 个导入 UIKit，15 个声明 UIKit 到 SwiftUI 的视图或控制器封装，分类有重叠。聊天输入、原文选择、预览、相机、远控键盘都有原生依赖。Android 的 `app/src/main/java` 有 231 个 Java 文件，60 个导入 Android View 或 Widget。整个 `app/src/main` 未发现受版本管理的 Kotlin 文件。文件数量不能换算成代码复用率。
- [移动 Agent 适配层](../../MaiChat/MobileAgentAdapter/MaiMobileAgent.h) 提供进程内 C 接口。现有 Swift 和 Java/JNI 宿主只向新视图提供显示数据和动作回调。账号、持久化、网络、审批及任务执行保持原归属。共用的业务判断应归已有核心或由同一份清单生成，不在新 UI 内维护另一份会话或厂商状态。
- 先保留系统返回手势、键盘和输入法、相机和相册、推送、权限、视频播放与远控画布。可以共享按钮布局和状态。回退手势、沉浸式边距和读屏调用由系统处理。

## 选型对比

| 方案 | 哪部分共用 | 对 MaiChat 的影响 | 建议 |
| --- | --- | --- | --- |
| 现有双原生 + 同源规则 | 样式、能力、展示条件、测试数据 | 可分批改 Android，iOS 已有页面保留。页面布局仍需两份代码 | 马上可行，适合存量页面 |
| Compose Multiplatform | Kotlin 组件、布局与交互 | 现有两端可各嵌一块共享 UI。要重写迁入的视图，并处理 iOS 的尺寸、手势、字体和键盘 | 一份新页面源码的首选试点 |
| Skip / SkipUI | 支持范围内的 SwiftUI 代码 | 适合纯 SwiftUI 组件。Android 由 Compose 实现，UIKit 控件需另做适配，Windows 端独立构建流程需先验证 | 如果首要目标是保留 Swift 源码，做小组件对照 |
| Flutter | Dart 组件和渲染 | 可以逐页嵌入。需要 Dart 与 Flutter 引擎，现有媒体视图和手势混排要实测 | 两端愿意重写较多界面、追求高度一致绘制时考虑 |
| React Native | React 组件和交互 | 可以按页面嵌入，需增加 JS 工具链及原生接口 | 当前项目缺少可直接迁入的 React 移动界面 |
| Qt Quick | QML 组件和 C++ 接口 | 可以利用 C++ 经验；桌面大量 Qt Widgets 布局仍要重新设计为触屏 QML | 只有桌面也计划做 QML 迁移时再优先评估 |

### 对工程落地影响最大的限制

1. [Compose 支持平台](https://kotlinlang.org/docs/multiplatform/compose-compatibility-and-versioning.html) 覆盖项目的 iOS 16 和 Android API 26 最低系统。iOS 可通过 [SwiftUI 互操作](https://kotlinlang.org/docs/multiplatform/compose-swiftui-integration.html) 嵌入页面，Android 通过 [ComposeView](https://developer.android.com/develop/ui/compose/migrate/interoperability-apis/compose-in-views) 接入当前 View。原生控件混排必须验证 [iOS 手势交接](https://kotlinlang.org/docs/multiplatform/compose-ios-touch.html)。
2. Android 当前为 [AGP 7.4.2](../../MaiChat/android/MaiChat/build.gradle) 和 [Gradle 7.5.1](../../MaiChat/android/MaiChat/gradle/wrapper/gradle-wrapper.properties)，本机 Xcode 27.1。按 [Kotlin 官方兼容表](https://kotlinlang.org/docs/multiplatform/multiplatform-compatibility-guide.html)，例如 Kotlin 2.5.0 这一行的 Gradle 下限为 8.14、AGP 下限为 8.8.2、列出的 Xcode 为 27.0。采用这一组合须评估构建升级和 Xcode 实际兼容性。先验证两端普通 Release 打包、ARM 原生库和安装启动，再评估页面。不要为试点直接替换主项目构建链。
3. [Swift Android SDK](https://www.swift.org/documentation/articles/swift-sdk-for-android-getting-started.html) 解决 Swift 代码与 Java 的互操作。[SkipUI 支持表](https://skip.dev/docs/modules/skip-ui/) 说明了 SwiftUI 覆盖边界及 UIKit 视图限制。[Skip FAQ](https://skip.dev/docs/faq/) 还列出 Windows/WSL 支持限制。应验证 Windows 协作者能否独立产出 Android 安装包。
4. [Flutter Add-to-App](https://docs.flutter.dev/add-to-app) 和 [React Native 既有应用集成](https://reactnative.dev/docs/integration-with-existing-apps) 均提供渐进接入方式。Flutter 的 [Android 原生视图](https://docs.flutter.dev/platform-integration/android/platform-views) 存在合成性能与显示效果取舍。Qt 参考 [Qt Quick 与 QML](https://doc.qt.io/qt-6/qtquick-index.html) 及 [Android 嵌入](https://doc.qt.io/qt-6/qtquick-for-android.html)。

## 最小试点和决策标准

**先取创作中心「更多」菜单做样板。** 它同时包含样式、动态选项、禁用态和异步确认，又能避开播放器与富文本长列表。近期若需要立即修正 Android，可先用原生菜单对齐。如果已决定立刻验证共用 UI，可以先固定行为用例，再在隔离样板里实现同一菜单，避免重复重写。

| 操作 | 两端要得到的同一结果 |
| --- | --- |
| 打开、切换浏览厂商、取消 | 只列当前浏览厂商的型号，关闭时丢弃未提交选择；草稿、已确认型号与思考强度不变 |
| 选新型号、等待、成功或失败 | 一次点击仅提交一次。等待中防重复，确认后更新，失败保留旧值并可重试 |
| 切换账号、切换会话、收到迟到回执 | 只更新匹配的账号、设备、会话和请求，不能改变新页面选中态 |
| 打开绑定桌面会话 | 仅提供所属设备允许的厂商、型号、思考强度和操作，保留原审批边界 |
| 浅色、深色、大字、横屏、小屏、手势返回 | 使用同一组脱敏数据，在两台设备检查文字截断、遮挡、选中态、点击范围、回退与读屏 |

先在原版本记下两端包体、冷启动、菜单首次打开耗时、滚动卡顿和连续开关后的内存；在相同设备、相同 Release 配置下重复测量。产品是否接入由这些实测和维护成本决定。若共享版每次改一个选项仍要改两套页面，或需要另建一套业务状态才能工作，保留双原生。若一处改动能在两端生效且回归可控，再扩到设置行、空状态、审批卡片，最后评估聊天长列表。

## 本次验证

- `python3 MaiChat/scripts/generate-typography.py --check` 通过，当前风格为 classic。
- 使用 JDK 17 离线运行 Android 的 AIAssistantActionMenuTest、AIAssistantMainNavigationTest、MobileSkyStyleTest，分别 11、3、2 项通过。默认 JDK 11 无法读取 WebRTC 的 Java 17 字节码，验证时仅为本次 Gradle 命令选择已安装的 JDK 17。
- 这是选型调研。未接入新框架、未修改应用或构建配置、未在真机进行框架性能对比，暂无包体增量、复用百分比或工期实测值。
