# Android 历史回归中三项既有夹具漂移

记录时间：2026-12-09 17:41 CST。平台：Windows JVM、Robolectric SDK 34；本记录不涉及设备或正常 Android 301 的账户、聊天、剪贴板和运行进程。

Root 在 local-only history 候选源码上跑扩大回归，115 项中 3 项失败；随后仅将
`RemoteIMSessionController.java` 和 `TencentIMClient.java` 临时恢复到 HEAD 基线，定点运行以下三类，15 项仍出现完全相同的 3 项失败。
Root 报告基线源码短提交号为 `33a`，对照后已精确恢复候选产品文件。这里的实际运行结果来自 Root；负责窄修的 Android agent 没有运行构建或测试，也没有操作 Git 或设备。

复现命令在 `MaiChat/android/MaiChat` 目录下执行：

```powershell
.\gradlew.bat :app:testDebugUnitTest --tests com.kongshang.maichat.GroupChatParityTest --tests com.kongshang.maichat.RemoteIMToolFieldsTest --tests com.kongshang.maichat.RemoteIMToolTitleTest
```

候选首次结果存放在 `.cache/local-only-history-20261209/jvm-regressions-first/`；基线对照 XML 位于 `.cache/local-only-history-20261209/jvm-three-baseline/`。这两组证据必须保留其原始结果，不能将修夹具后的结果回填到基线记录。

## 复现、预期与证据

| 测试 | 操作与预期 | 基线及候选共同失败 | 根因与窄修 |
| --- | --- | --- | --- |
| `GroupChatParityTest.upgradesVersionSevenByRemovingOnlyDuplicateRemoteMessages` | 建立实际 v7 库，升级到当前版；只删除同 owner/group/remote ID 的重复群消息，保留待发、其他群、其他账号和私聊 | 创建 `messages_owner_order_idx` 时 `no such table: main.messages` | 原夹具只建 `group_messages`，缺少真实 v7 已存在的 `messages` 和目录。手写完整 v7 表、列及当时的索引，不调用新版 `onCreate` 伪造旧库；保留原重复清理断言，增加私聊、目录及跨群/账号保留检查 |
| `RemoteIMToolFieldsTest.directoryAndOutputAreLazyAndHaveIndependentUnicodeSafePages` | 折叠时字段值不披露；展开后目录和输出各自按 8192 UTF-16 边界安全分页，点击一个字段不扩大另一个字段 | line 101 期望 `View.VISIBLE` 的数值 0，实际为 `View.GONE` 的数值 8 | 共享字段行在 value 后加入了 status；旧 `more()` 的 child 2 已是状态文本。按实际“显示更多”动作定位，保留所有可见性、空值、原文和 Unicode 独立分页断言。该 canonical-card 夹具使用已拥有的只读字段快照，不是 SDK 取数测试 |
| `RemoteIMToolTitleTest.mountedLongCommandRetainsSelectionThroughStatusAndOutputUpdates` | 点击真实工具分组摘要，展开长命令；状态及输出变化后复用挂载控件，并保留原选区和完整输入 | line 85 将 `LinearLayout` 直转 `TextView`，抛 `ClassCastException` | 共享 `MessageRowView` 中的 ToolRun 现在使用容器承载 summary。确认实际共享行类型后，定位其可点击摘要 TextView。原后续标题、badge、节点身份、原文及选区 2..10 断言保持不变 |

Fields 失败中的 0/8 是 Android 可见性常量，不是 child 数量。Title 原测试没有横向偏移数值断言；本次没有删除或替换任何此类断言，也没有改其他选择/滚动测试。

## 首次窄修后的 14/1 与窗口生命周期

Root 首次重跑上述三类，实际 15 项中 14 项通过、1 项失败，无 skip；XML 保留于
`.cache/local-only-history-20261209/jvm-three-fixture-first/`。v7 与 Fields 已通过；
Title 的 `mountedLongCommandRetainsSelectionThroughStatusAndOutputUpdates` 在 line 94 因
`shell == null` 失败。该轮 Title 文件 SHA256 为
`8D7FBEE9AEA709820EEC4519B3C08F762819594C8B7E0C155179598546975CC8`。

继续按源码查证：`ChatMessageRows.finish` 在展开时仍投影摘要和独立原始消息行；
`RemoteIMMessagePresentation.groupSummary` 的内部 `calls` 明确为空。因此本夹具没有把工具卡合入摘要行，
不能据 `getChildAt(1) == null` 推断成单行内部结构。实际边界是共享 `MessageRowView.bindLifetime`
将 current 条件绑定到 `row.isAttachedToWindow()`；原夹具从未挂到窗口，点击虽返回 true，
`disclose` 的生命周期校验拒绝了展开，adapter 仍只有折叠摘要。

第二次只改 Title 夹具：使用自有普通 `Activity.class` 的 Robolectric 窗口承载 list，
不运行 `MainActivity` 或账号/SDK 生命周期；先要求摘要真实 attached，点击后要求 adapter count 为 2。
按 adapter 中原始消息 ID `call` 定位实际可见行，再对该行唯一直接子卡片进行检查；
状态/输出更新后仍分别要求同一 shell、同一卡片、同一 title、同一 input 和选区 2..10。
没有从任意 root 搜索 tag 来替代保留检查，也没有绕过生产生命周期校验。该次修正待 Root 重跑。

## 冻结输入与验证边界

本次只改上述三份测试及本诊断文档，没有修改产品行为、跳过测试、吞掉失败或更改期望值来放宽原验收。

| 文件 | SHA256 |
| --- | --- |
| `GroupChatParityTest.java` | `D57ECB36E0825DE89CEA7D4E69615ED0F9B31D8ED75E8455FD14279549E1D30B` |
| `RemoteIMToolFieldsTest.java` | `37CB10AFEBBA2799A6AF6C6575E8F0C412B90A3891CDAB09DC289A2A3988B61E` |
| `RemoteIMToolTitleTest.java` | `C851A6B2AD60C67E785E163390872EC3EB7F83995E42D184520CE39710E16253` |

产品冻结校验值仍为：Controller `611F870B5691EB6BF540801D793F50A9C6D6CE6F4E734AF24E2D52005E214933`、Tencent client `6FE6D3CEA6B52E7488FBF01DCA2C842A82DEBF50FB5DE16156AB8A0231821EF8`。

首次窄修后的实际结果为上述 14/1；第二次 Title 窗口夹具修正后的结果待 Root 用同选择器重新构建和运行后记录，此时不宣称全通过。这里的 JVM 结果不能替代 isolated Android 实际 SQLite/UI/0100 像素锚点验证，更不能替代正常应用的实机验收。

## Root 最终执行

第二次修正后，Root 执行原扩大选择集，实际 115 tests / 0 failures / 0 errors /
0 skipped。这包含上述三类全部十五项，没有 skip 或改成只跑新测试。
XML 和汇总保存在 `.cache/local-only-history-20261209/jvm-regressions-final/` 与
`jvm-regressions-final-counts.json`。独立只读复核确认没有放宽旧意图；此结果
仍只代表 JVM 层，原基线 15/3、首次扩大 115/3 与首次窄修 14/1 全部保留。
