# Android 额外键盘专项的实际边界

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
