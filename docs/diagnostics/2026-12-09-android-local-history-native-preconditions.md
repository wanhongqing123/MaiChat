# Android local-only history 首轮 native 前置条件记录

日期：2026-12-09；平台：Root 管理的 Android 实机、独立应用 `com.kongshang.maichat.isolated`，versionCode 301。
本记录涉及 owned SQLite 与自有测试窗口；不读取正常账户、聊天或剪贴板，不替换正常运行应用。

Root 已报告 JVM 扩大回归 115/0。首次新 isolated 产品 APK（SHA 前缀 `9b654`）、测试 APK（前缀 `e5abe`）
运行五项 `AutomaticHistoryInstrumentedTest`，实际 3 项通过、2 项失败；正常应用 APK（前缀 `4c`）前后校验一致。
完整运行日志为 `.cache/local-only-history-20261209/local-only-native-native.log`，
已拉取证据在同目录 `local-only-native-evidence/`。完整 APK 身份由 Root 的中央验收记录提供，本记录不补猜缺失的哈希字符。

## 已观察到的边界

`groupHeldFingerAtPositiveNearTopKeepsItsOriginalSourcePixelAnchor` 在释放分页前的
“actual original Markdown body owns focus”断言失败。输入回执与 scroll trace 对应 owned 前缀
`325640cb-12e5-4940-902c-be9af370e2c6`：

- 实际 viewport 全部可见，global bounds 为 `[0,199][720,1480]`；起点落在非 TextView、不可点击、不可长按的空白条。
- 16 次真实 MOVE 将 scrollY 从 440 移至 160，request count 为 2、loading 为 true，手指和 SQL page 仍保持 held。
- 失败前固定原消息 `group-message:owned-row-0100` 仍是实际源，viewport Y 为 -144，20 行尚未 prepend。
- cleanup 的 ACTION_UP 回执仍标记 page held，随后清理释放。该次没有分页应用后的像素证据，不能声明后续锚点通过或失败。

原 trace 没有记录 focus owner、touch mode、窗口焦点或 IME 状态，因此无法从该轮数据判断旧键盘场景是否影响焦点，也不能据此归因产品历史分页。

`groupReentryRevealsHiddenCachedRowsBeforeReadingSqlAgain` 在初次 `scrollTo(0,0)` 后、正式 demand 前，
固定源 0100 的 `getGlobalVisibleRect` 断言失败。原夹具将 scrollTo、全局可见性检查和 demand 放在同一个 UI runnable，
没有等待实际绘制帧。该次缺少其专属几何回执，不能将其当作缓存展开或分页完成后的失败。

## 复现与本次仅测试的调整

由 Root 在同一 isolated 产品 APK 上重编测试 APK，并定点运行：

```text
com.kongshang.maichat.AutomaticHistoryInstrumentedTest#groupHeldFingerAtPositiveNearTopKeepsItsOriginalSourcePixelAnchor
com.kongshang.maichat.AutomaticHistoryInstrumentedTest#groupReentryRevealsHiddenCachedRowsBeforeReadingSqlAgain
```

旧 positive 用例只增加观测：每个既有 trace sample 记录自有窗口焦点、touch mode、IME 可见性、窗口可见框、
实际 focus owner 的 class/known owned source tag、selectable/选区、布局请求和固定源的实际全局矩形；
同时监听该自有树的 global focus change。没有调用 requestFocus、修改 IME、增加旧手势等待、变更动作路径或放宽原焦点/选区/像素断言。
记录不包含正文、草稿内容、账户或剪贴板。

新 reentry 用例将定位和读取分开：在 owned `restoringGroupScroll` setup 边界内单独请求 scrollTo，
等待真实 OnDraw 回调及该 traversal 结束后的 posted receipt；随后要求布局请求结束且同一源 0100 实际可见，
再采原始 Y 并发起原 production paging demand。一直固定原 source ID，不改为新的 first ID。
SQL worker 仍 held，额外 SQL request 为零、40 行展开、原源可见和 Y 差不超过 1px 的断言保持原样。
setup、定位请求、实际绘制、demand 前和 cache 应用后几何均写入 `group-frame-observations.json`；即使断言失败也由 cleanup 输出。

本次只改 `AutomaticHistoryInstrumentedTest.java` 与此记录；产品、JNI、键盘策略、播放与选择行为均未改。
该次冻结测试源码 SHA256：`55ABC2BB5FB320B22D7B56E6D58CA3A4C6932D7268FD428C4C52C63C5CC22D61`。

## r2 定点回执与初始 fullScroll 动画

Root 用同 isolated 产品定点重跑上述两项，实际 1 项通过、1 项失败：旧 positive 用例完整保留焦点、
原选区、手指 held 的固定源 ≤1px 以及位置补偿断言，全部通过；新 reentry 仍在 demand 前的前置可见性等待失败。
证据为 `.cache/local-only-history-20261209/verify-local-only-r2-evidence/*group-frame-observations.json`，
日志为同目录 `verify-local-only-r2-native.log`，不能把该轮记作 reentry 展开失败或整体通过。

新 reentry 的实际回执：定位前 scrollY 为 5095、0100 top 为 16；单次定位请求后 scrollY 为 0、
0100 global Y 为 215 且可见；86ms 后实际绘制回执中 scrollY 为 5745、0100 global Y 为 -5729 且不可见。
整个过程中 layoutRequested 为 false、IME 不可见、touch mode 为 true、实际焦点一直属于原 0100 的 MarkdownBodyTextView。
这排除了用“没有实际焦点”或“键盘弹出”来解释该轮 reentry 失败。

只读调用链确认：`MainActivity.applyPreparedGroupRows` 的布局回调先清空 `groupAnchorLayout`，
在先前捕获的 following 为 true 时调用 `scroll.fullScroll(View.FOCUS_DOWN)`；仓库没有另一个 `scrollGroupToBottom` 路径。
本机 Android 35 SDK 官方源码 `android/widget/ScrollView.java` 的链为：
`fullScroll`（1279）→`scrollAndFocus`（1310）→`doScrollY`（1418）→`smoothScrollBy`（1434），
由框架内部 scroller 启动动画；`computeScroll`（1537）在后续绘制继续推进坐标。
公开 `scrollTo`（1981）只改变即时坐标，不终止已有动画；真实触摸 ACTION_DOWN 的处理（约 805–810）会终止旧动画。
`groupAnchorLayout == null` 因而只证明布局回调已执行，不等于初始尾部动画已结束。
r2 的定位前 5095 和绘制后 5745 均尚未到该窗口实际末端，说明新夹具在初始定位仍推进时进行了程序定位；
该定位刻意处于 restoring setup，既没有真实新输入，也没有取消框架动画。目前没有证据表明正常新手势会被旧尾部覆盖，不修改产品。

下一轮只调整新 reentry 的前置时序：等待公开 `!canScrollVertically(1)`、固定最新源 0119 的实际全局可见性，
并要求 layout/anchor pending 均已结束；记录 `reentry-latest-ready`。
接着复用已有 `warmNewerGesture`，在真实尾部发 newer 方向输入并等待原有状态回执，
要求同窗口的 rows、page request count、exact anchor、像素位置与 draft 都未改变。
它沿用既有 helper 的原流程，不新增盲等、反复 scrollTo、隐藏 scroller 接口或关闭平滑滚动。
随后才执行已有的单次 scrollTo→真实 draw→固定 0100→demand。
原 extra SQL request 为零、固定 0100 可见和 ≤1px 断言全部保留；旧 positive 用例及产品文件完全不变。

本轮冻结测试源码 SHA256：`D9472463B5DD6A3F38B3A6F396E53308BD6F7A6B81DE3ADAE0CA799D8FFFCFB8`。
负责窄修的 Android agent 未构建、未执行测试、未操作设备或 Git；本轮 reentry 及随后完整五项结果，待 Root 实际运行后记录。

Root 随后实际执行：同一产品 APK `9b6549c6...`、最终测试 APK `aec6409e...`，
reentry 定点 1/0；再运行完整五项，同轮 5/0、54.727 秒。正常包 SHA 前后保持
`4c49522b...`，没有读正常账号或改 IME。原失败及首次 focus 前置不稳定仍保留。
完整 frame receipt 显示真实尾端 scrollY5791 后，单次程序定位在真实 draw 后仍为
scrollY0，固定 0100 实际 Y16；缓存从 20 展开 40 后 scrollY7040，但同源 0100
仍为 Y16，additionalSqlRequests=0。旧 positive 全部原焦点、选区、补偿和 ≤1px
控制也通过。该直接 demand 的缓存测试不冒充新的真实手指测试；独立的原手指槽
仍承担输入/物理滚动验证。原生图片已由 Root 查看。
