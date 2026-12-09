# Android 额外键盘专项的实际边界

## 后续：正式系统正控与默认 IME 诊断分开

以下为同日后续结果，前文阶段的失败原件继续保留。产品代码和正常 301 没有更改。

新增 r22 只记录 pre-IME、普通 view tree、Window.Callback 和 touch-mode 变化，所有
委托返回值原样转交。实际 DOWN/UP 都进入 pre-IME 且返回 false，之后仅 UP 进入
普通 view tree/Window.Callback；没有 touch-mode transition。非编辑正文却仍由隐藏的
IME 标记为 active。因此不能把缺失 DOWN 解释为首次按键仅用于退出 touch mode。
按 [AOSP 输入阶段](https://android.googlesource.com/platform/frameworks/base/+/refs/heads/android15-release/core/java/android/view/ViewRootImpl.java)，
定位精度止于已观测的 pre-IME 返回之后、post-IME 应用入口之前；没有记录 IME 的
finished callback，不能断言某个供应商具体返回 handled=true。

r23 只对自有非编辑窗口设置公共
[FLAG_ALT_FOCUSABLE_IM](https://developer.android.com/reference/android/view/WindowManager.LayoutParams#FLAG_ALT_FOCUSABLE_IM)，
finally 恢复原 bit；未改设备输入法、未强制设置全局 touch mode，也未改正文、真实 movement 或产品。
同一套硬断言实际 1/0：prime/baseline/guarded 三阶段各有 DOWN1+UP1，自然 touch-mode
真→假，真实 link 0..11、scrollY416→320、guarded 同几何 ≤1px、superseded1，截图已看。
这是系统 broker 真正送达的正控，不是组件直调；它也没有解决默认 IME 窗口的边界。

随后将同一 fixture/oracle 纳入三个正式 test-only Java 文件：共享
`HistoryScrollViewNativeFixture`、六例 `HistoryScrollViewInstrumentedTest` 和独立
`HistoryScrollViewDefaultImeDiagnosticTest`。默认 IME 原硬断言没有删除或转成成功；
只有明确 opt-in 才运行该诊断，未启用会在 Activity 创建前清楚报告未运行。
非 isolated 调度同样在打开测试页面前跳过；实际执行时仍强制核对 owned package/focus。

正式入口 `MaiChat/android/MaiChat/scripts/run-owned-keyboard-controls.py` 验证 APK manifest、
选定 serial/model、测试输入与当前安装 SHA，仅安装 isolated test APK；前后核对正常
和 isolated 产品 SHA。严格检查实际六/一份 owned result、case 集合与全部断言。
AndroidJUnitRunner 的 assumption 为 -4，不能凭 `OK` 摘要认绿；脚本同时拒绝
负状态和零执行，依据 [官方状态定义](https://github.com/android/android-test/blob/main/runner/android_junit_runner/java/androidx/test/internal/runner/listener/InstrumentationResultPrinter.java)。
该检查及安装前超时不得停止目标的修正，均经独立只读复核。

正式 r24 test APK：`48a72baf46f63d75369a2ba4ee4dd116f78ae0984d4d57029c8ac108b1cf8c9a`。
构建基线 2940dd3e，未提交测试输入另有逐文件 SHA 清单；APK 不是仅靠 HEAD 推断。
正式 runner SHA：`c1d716bd00b4bd5a98ee03ea8b80bea005ca53364b0c82843c721b5138fd52fa`。

- `formal-r24-controls` 整组 **6 passed / 0 failed / 0 skipped**（14.613 秒），六份
  `assertionsPassed=true`。四例为原生 caret/rectangle/selection/accessibility，另有
  明确标记的 Window component 和 owned non-IME system broker，各自不混用。
- 本轮起始 touch mode 已 false，没有执行 prime；自然退出 touch mode 的证据保留
  为前一轮 r23，不能倒填成本轮覆盖。
- `formal-r24-default-ime-diagnostic` 明确 opt-in 后实际 **0 passed / 1 failed**：
  起始已经是 keyboard mode，baseline 仍 DOWN0/UP1。诊断红灯和结果 JSON 完整保留，
  没有 assumption 绕过。非 IME 正控与此诊断分别报数。

设备为 PKD130 / Android 15 / API35，测试 manifest targetSdk34；已安装 isolated
宿主 versionCode301、SHA `9039204920918618bd7d960fe3cd108b580a1506e59a07bc344e81cde9a38127`。
正常 301 与此宿主前后 SHA 均精等，没有重装产品、读正常账号/聊天/剪贴板。
结果位于 `.cache/android-shared-markdown-history-20261208/formal-r24-*/`；只有自报
owned 目录的 PNG/JSON 被拉取。默认 IME、实体键盘、正常聊天页和完整历史生命周期
仍不在已通过范围，不能报“Android 键盘全部修复”。

## 先前阶段记录

2026-12-09，PKD130 / Android 15 / ARM64，限定自有
`com.kongshang.maichat.isolated` 页面；正常 301 包在所有执行前后 SHA256 均为
`4c49522b85136ab6e50e03f3d5cc3c707ddc9b506ef9b47b06ae37fbe8dae0e0`。
本轮没有读取正常账号、聊天、剪贴板或应用数据，没有真实模型请求、链接激活或网络导航。

## 操作与硬性预期

使用实际共享 Markdown 渲染的两个链接，在可选择正文中保留真实焦点和折叠选区；
将第一行滚到视口上方。普通 DPAD_DOWN 应选择第一个真实 ClickableSpan 并将它
滚入视口；开启历史 prepend 保护后，同一操作必须同样生效，取消旧锚点恢复一次。
系统注入路径与公开 Window.Callback 组件路径分开记录，后者不能代替硬件或系统输入验收。

## 已实际取得的结果

- r19r2 两项执行 1 过 / 1 失败：公开组件分发通过；UiAutomation 接受按下和抬起，
  自有 Window.Callback 仅收到 UP，没有收到 DOWN。
- Android 15 的公开 AOSP `ViewRootImpl.EarlyPostImeInputStage` 确有离开 touch mode
  时消费导航 DOWN 的路径。这只是候选解释，不能凭它推断本设备已切换成功。
  参考：
  <https://android.googlesource.com/platform/frameworks/base/+/refs/heads/android15-release/core/java/android/view/ViewRootImpl.java>。
- r20 的准备条件修订先遇到 runner 阶段白名单遗漏，尚未安装或执行；修 runner 后，
  同 APK 两项 1 过 / 1 失败，失败是条件谓词嵌套主线程同步调用。日志均保留。
- r21 修正测试线程调用后，两项仍 1 过 / 1 失败：首对注入按键被接受，但正文仍在
  touch mode、DOWN 仍未送达，不满足键盘准备条件。没有放宽为“注入成功即通过”。
- r21 公开组件分发实际通过，baseline/guarded 均各收到一对 DOWN/UP；选区都从
  `0..0` 变为真实链接范围 `0..11`，scrollY 均 `416→320`，原正文和焦点保留，
  guarded superseded 恰为 1。已看自有原生截图，第一链接选中且位于视口顶部。

## 输入、证据与交付状态

缓存目录 `.cache/android-shared-markdown-history-20261208/` 保留每轮 build/device
JSON、完整 native.log 和仅来自测试自报目录的 PNG/JSON。r21 test APK：
`38089ec51bf9278cfa96b16b5275364c3943d01745a8cbb260bc4f2a3550530d`。
消费者是实际已安装的自有 r14 产品包，只有测试 APK 更新。

测试源码已备份至
`.cache/android-shared-message-presentation-20261208/passive-layout-native-controls/r21/HistoryScrollViewInstrumentedTest.java`，
SHA256 `b7e357590afc757b301ae6027ca282bbc25340f181e07aa4de7a736a6ae20402`；
未将仍失败的系统输入测试放入正式自动回归，也没有改动 Android 产品代码或重装正常 301。

当前结论仅为组件导航、选区和滚动保护控制通过。系统注入/外接键盘端到端仍未验收；
需能真实送达导航 DOWN 的输入环境后继续同一硬断言，不能把本记录写成“额外键盘全部完成”。
