# Android 共用消息行与源适配验收记录

2026-12-09，Windows 协作端，PKD130 / Android15。普通消息与 Creator 已使用同一具体消息行。补入 scoped passive-layout 窄修后，正式工作区301的14类 JVM 实际84/0；同一最终隔离业务 APK 的所选原生集为原15项加正位置持指锚点1项，r16实际16/0。r14同原场景保持原 source100、真实焦点和`0,0`选区，Y=-144→-144，没有清焦点绕过。Creator SAVE 的独立 r11 真机3/0及实际 MediaStore URI 证据继续保留，不混入 r16 的16项。

原始15项9PASS/6FAIL、定点6项5PASS/1FAIL、r4的+40px和r8/r10的持指+56px均保留。后续焦点单变量对照与 SDK35 路径支持 focused layout-caret 机制，但未声称已捕获完整 ART 起始调用链。独立低层控制目前4/5通过，键盘项尚在修正其未启用 guard 的普通导航前提。正常301尚未构建或安装，Source commit仍待 Root 最终键盘检查与评审；正常300保持原样。

本文只整理既有源码、receipt、日志及已取回证据；写本文没有运行构建、ADB、安装或测试。原失败记录、fixture 修正和 driver parser 修正分别保留。

## 输入、版本与正常包保护

- 完整产品输入为 `.cache/android-shared-message-presentation-20261208/candidate/checkpoint-04/`，含13个原产品文件与8个新增产品类。`integration-manifest.json`、`frozen-manifest.json` 逐文件记录字节；freeze 共59个文件。freeze manifest SHA-256 为 `f8cee7b52492732d02881d286c347c16cdf8e4c464b774625e44936eeaed66b0`。
- 单一完整 patch 为 `shared-rows-in-progress.patch`，447,523B，SHA-256 `f23d2d21a43e810d3eb1f092a16e7809d0f4e3ee929eb7b7c5b184bfc775a808`。04后由 Root 转入正式工作区候选301；这是工作区/验收输入身份，不代表已发布或已替换用户正常包。
- JVM receipt 的 overlay 基线 HEAD 为 `002357c1d6c62872adfeaa9ebd17ceb50c4cd878`。后续 group test 构建记录 HEAD 为 `5bb9bd79b3564d3daa70cf05d6bf9bb29bb2ed3a`；产品身份还必须核对文件 manifest/APK SHA，不能只以该仓库 HEAD 代替未提交的 Android 候选字节。
- 修复前原生业务 APK 为 `shared-native-r2.apk`，1,692,105,760B，SHA-256 `c8402ac3afc490a3735304f74a63f9a1545d3f358842648fbbadce57057fd16f`，包名 `com.kongshang.maichat.isolated`、versionCode301、`USE_LOCAL_UI_AUTH=false`。r3至r13列举的 verify 阶段复用该业务 APK，修改的是自有 test APK/观测夹具；r11 SAVE 的3项属于这份业务 APK。
- 被动布局修复的精确5文件输入为 `.cache/android-shared-message-presentation-20261208/passive-layout-candidate/checkpoint-03/`，已由 Root 按 SHA 落入正式 WIP。manifest SHA-256 `a0c62e0673a27ba9dd884065f555b918a1191ca2d4af894fb48336aa6b16b7ba`，patch SHA-256 `075a83b8fefd763fa126361fd51c715a556130faf311764ed04e0e3966e50211`；只含 MainActivity、MarkdownContentView、MaiChatTypography、新 HistoryScrollView 和新 MarkdownBodyTextView。
- r14/r16 使用修复后隔离业务 APK `shared-native-r14-fixed-positive.apk`，1,692,189,732B，SHA-256 `9039204920918618bd7d960fe3cd108b580a1506e59a07bc344e81cde9a38127`。r16 test APK 为 `verify-shared-r15-controls-r2-test.apk`，1,868,531B，SHA-256 `1040d9e299365f00a0036ec4b597e133404435304ebe2bd66846f4b0ab8f7b02`。这是隔离包和正式工作区候选身份，不是正常301交付或已提交源码身份。
- 正常安装包保持 versionCode300，SHA-256 `417294f783ff2a83b00766c2943fbdc5944d9a45516a74be81b56a55ca2154c5`。各列举 device receipt 的 before/after 均精等此值。本轮只对正常包读取 APK 路径/校验值，没有对它执行替换安装、卸载、清数据或强停；未读取正常账号、聊天数据或系统剪贴板内容。APK 相同不等于已验正常账号界面、正常进程全部生命周期或网络行为。

## 复现目标与实现归属

使用 owned isolated source，分别打开普通私聊、群聊及 Creator 本地/远端快照，比较同类文本、引用、附件、工具字段和菜单。预期相同内容由同一具体类组成，逐条历史不再附带“引用/用时…复制”footer；活动状态只在一个当前 runtime tail。源 ID、原文、工具分页和旧阅读锚点不能因换壳丢失。

`MessageRowView` 实际拥有普通收发 shell、MarkdownContentView、quote、media、decision 和有序 typed block 组合；`MessageToolCardView` 是共同的字段 View renderer。`RemoteIMToolCardView` 只保留原披露状态和 domain-to-typed-data 适配，旧 View 组合已退役。`RemoteIMMessagePresentation` 与 `AIAssistantMessagePresentation` 输出不可变展示值；Creator 没有返回旧 MessageRow 的工厂 wrapper。欢迎页不是消息，ActivityBubbleView 是一个非历史 runtime tail。

适配值分开保留真实逻辑 message、display fragment、part/call/task/request、SDK remote ID、canonical scope/card，以及 child session 身份。QuestionConversation 的 displayId 不会作为源消息 ID 发送。remote image 只有真实 receipt/cache/download 就绪才能取得本地 path；设备相对 tool path 不授权读取同名 Android 文件。child 动态详情不能借 selected-root 身份读取，group quote 不能虚构原 sender 没有的字段。

Markdown 仍复用既有共享 md4c/JNI/投影路径。路径检查、文件/媒体 metadata、缩略图和异步 source preparation 使用既有 worker/队列；既有 bounded question/tool reduction 的原执行位置仍有明确边界，不能据本批宣称全 App 所有 JSON/布局/I/O 都已离开 UI。

转发使用真实普通内容，经同一联系人 picker 进入已有普通 sender，建立新的 outgoing ID；没有伪造 SDK 源消息，也没有用 OS share 代替 FORWARD。每个 Activity 的单调选择 generation 在离开、打开私聊/群聊和搜索定位时更新；A→B→A 不会让旧 forward/read/export 许可复活，分页、metadata 和 redraw 不充当新选择。

## 已观测的功能 RED 与窄修

- 旧 shared-row fixture 的同 timestamp 身份顺序错误保留为 fixture failure。只改测量前提后，正式 b2 对同样4条语义断言产生真实4FAIL；候选02同断言4/0。没有通过删 source/菜单/footer 断言过关。
- 新 tail8 在正式 b2 为6项 missing ActivityBubbleView、1项真实 completed-footer FAIL、1项 child-only 负控 PASS。随后才迁移原 retry13/native1 的访问方式；六字段、owner/turn/account、null、changed=false、same-View/bounds、0 body-adapter notify、draft/Send/Stop 和 StrictMode 断言保留。
- forward-r2 的初版缺少真实 Main/Legacy/renderer 前提属于 fixture 错误，不是 ABA RED。可靠 owned 队列/实际 picker/sender 夹具随后观测到2个 ABA 错误接受和2个正控通过；只补 UI selection generation 后，原4条断言字节不改得到4/0。
- rich4 最先2PASS/2FAIL定位到 `RemoteIMMessage` 构造中 `clean(text)` 的首个有损赋值。窄修为 `text == null ? "" : text`；身份仍 clean，blank-message 校验仍可 trim 后拒绝空白。snapshot、转发、copy/render 和存储保留原始 tabs/首尾换行，原 rich4 不作 normalize 后4/0。
- SAVE 的真实 source-entry 证据为 declared image/png：带扩展名 insert image/png，无扩展名 insert image/octet-stream。04把 typed declared MIME 传入既有 export worker，只有具体、语法有效且符合 image/video kind 的值覆盖 filename guess；未改 copy/owner/pending 逻辑。
- MIME r1 的 source 位于 App container 外，worker 正确返回 regular=false；r2/r3 的 provider descriptor 失败都没有借称 MIME 完整验收。独立 raw-PFD control 定位到 JDK17 `java.base/java.io` 未 opens 导致 close 的 InaccessibleObjectException。业务测试采用 Robolectric 官方外部 OutputStream seam；真实生产 worker 仍复制原 bytes、关闭流、执行 pending0，provider 不是手工发布成功。04该独立两槽2/0，含 exact MIME、source 不改、copy bytes、main-provider-I/O0 和 pending publication。它不代替真机 gallery save。

## checkpoint04 的 JVM82

实际 receipt：`.cache/android-shared-message-presentation-20261208/checkpoint04-all-r3-unit.json`，37.7817s，exit0、passed=true、零 skip/error/failure，`unexpectedWriters=[]`，overlay 与 Skill 均已恢复。没有使用设备或模型。

| 测试类 | 数量 |
| --- | ---: |
| AIAssistantMediaCardLayoutTest | 9 |
| SharedMessageRichEquivalenceTest | 4 |
| AIAssistantModelRetryTest | 13 |
| SharedMessagePresentationTest | 4 |
| AIAssistantActivityTailTest | 8 |
| SharedMessageForwardSelectionTest | 4 |
| AIAssistantArtifactThumbnailTest | 10 |
| ImAutomaticHistoryTest | 4 |
| RemoteIMAutomaticHistoryTest | 7 |
| GroupAutomaticHistoryTest | 3 |
| AIAssistantAutoHistoryTest | 7 |
| AIAssistantDisplayFilesTest | 3 |
| MarkdownRendererTest | 6 |
| 合计 | 82 |

MIME两槽是另一个独立 receipt/XML，不混加到此82：`checkpoint04-mime-green-unit-results/TEST-com.kongshang.maichat.SharedMediaSaveMimeTest.xml`。

修复后又对已经正式落入 WIP 的源实际运行14类84项：`.cache/android-shared-message-presentation-20261208/fixed-formal-all-unit.json`，47.8815s，exit0、passed=true，84 tests / 0 failures / 0 errors / 0 skips，`temporarySourceOverlays=false`、`deviceOrModelUsed=false`、`protectedSkillRestored=true`。该次在上表13类82项之外包含 `SharedMediaSaveMimeTest` 两项，是一次实际84项运行；不能用此前82与独立2项的分批记录冒充此次结果，也不把 JVM84代替原生验收。

## 原生15与定点6：失败不能合并抹去

证据根目录为 `.cache/android-shared-markdown-history-20261208/`。

| 运行 | 实际 runner 结果 | 说明 |
| --- | --- | --- |
| `shared-native-r2` | 15 run，9 PASS / 6 FAIL | 原始完整首轮，driver passed=false |
| `verify-shared-r3-r2` | 6 run，5 PASS / 1 group FAIL | 同业务 APK；原 driver 还在 evidence harvest 阶段失败 |
| `verify-shared-r4-group` | 1 run / 1 FAIL | 原 source 精确像素断言仍失败，见下一节 |
| `verify-shared-r5-group` | 实际 `OK (1 test)` | 首次 driver 单复数解析错误，原 passed=false 保留 |
| `verify-shared-r7-save` | 3 run / 3 FAIL | 菜单前的错误顶层 SAVE 能力断言，属于夹具前提错误 |
| `verify-shared-r8-positive` | 1 run / 1 FAIL | 原 source 恢复后、持指未 UP 时再次漂移+56px，产品问题仍在 |
| `verify-shared-r9-save` | 3 run / 3 FAIL | 菜单前把同文件的 `/data/user/0` 与 `/data/data` 路径别名按字符串判异 |
| `verify-shared-r10-trace` | 1 run / 1 FAIL | 同一+56px产品失败；method trace 不构成完整优化后 UI 调用链 |
| `verify-shared-r11-save` | 实际 `OK (3 tests)` | 实际 Creator SAVE、MediaStore MIME/pending/流字节与精确清理通过 |
| `verify-shared-r13-cold-baseline` / `cold-control` | 独立 baseline 1 FAIL / control 1 PASS | 冷态原 source 焦点对照，清焦点仅为诊断，非产品实现 |
| `shared-native-r14-fixed-positive` | 实际 `OK (1 test)`，runner6.087s | 新业务 APK，同原 source/focus/range 保持，Y=-144→-144 |
| `verify-shared-r15-controls-r2` | 5 run，4 PASS / 1 fixture FAIL | 键盘在无 guard 的普通 DPAD 正控先失败，待补有效原生导航前提 |
| `verify-shared-r16-full` | 实际 `OK (16 tests)`，runner476.708s | 原15项加新 positive1，同一最终业务/test APK 的一次所选集全绿 |

首轮9个通过包括共享 Markdown/CJK/链接/UTF-8、code font/viewport、typed retry、私聊 SQL/新阅读锚点和 Creator 普通异步历史入口。6个失败为群锚点、3个 ChatToolGroups 和2个 PcParity selector。它们不是“6个产品修复后全部通过”的凭据。

native-r3 修正仅触及夹具/观测：ToolRun summary 改按实际 typed 组件识别；owned offline Legacy session 满足实际 action fence；IM/Creator 都从真实 selectable input/cwd/output 字段读取；known-window 等实际首布局后核原 exact usage/bar/provider0；群聊先补 held/applied geometry。首次两个错误 `mergeMessages(peer,List)` 调用是编译/API错误，改为实际单 List API；原编译失败仍在。未为这些 selector 更改业务 APK。

修正后定点6中5个通过，群聊仍报 first-visible `owned-row-0100` vs `owned-row-0099`。held/applied 几何显示，正 padding 边界可让新 predecessor 成为 helper 的 first-visible，而原 source0100 的实际 bounds/原文可保持。更严格夹具因此改为通过真实 Source ID、display/tag、原始 Markdown/visible bytes 找回**同一原 source**，继续保留精确原 pixel 与 StrictMode0 断言；不是改成只比较任意第一行或放宽误差。

该定点6已真实完成，之后 driver 对 external `owned-im-tools-UUID` smallcapturepath 误按 private PcParity 校验而中止 harvest。原 `verify-shared-r3-r2-device.json` 的 passed=false 不改；`verify-shared-r3-r2-harvest-supplement.json` 仅补回14个 isolated owned PNG/JSON，harvestComplete=true，不将 runner 的1FAIL改成通过。补证只访问日志精确 UUID 路径/目录，正常包前后 SHA 保持不变。

## r4 的 +40px 与 r5 的0px样本

r4 原 source0100 held Y=-128，applied Y=-88，漂移+40px；scroll generation 从314增至328，差+14。`verify-shared-r4-group-native.log` 和 owned held/applied geometry 均保留。该数据尚未被归因为产品 restore、持续手势/fling 或观测时序，也没有通过额外等待、误差阈值或仅为变绿的产品修改消除。

r5 只加 bounded trace，最多1024条、实际无 dropped entries。原 gesture 参数、sleep 值、Source/原文/精确 pixel 和 StrictMode0 断言不改，生产 listener 不被替换。单次 r5 在 held-read/capture/release/page-ready/exact-assert 记录原 source0100 Y=16→16，0px，generation280不变；20→40行，原文 bytes 相同，测量窗 unfiltered main-disk violations=0。通用 first-visible 几何仍可标0099，但原 source0100 保持在16，不再将两种身份混算。

该日志实际为 `OK (1 test)`，SHA-256 `94e73654439685c6dd352dd53721d1353b7c3d1cdf95b1835ff2ee81e99d3e44`。旧 driver 错误期待 `OK (1 tests)`，因此原 device receipt passed=false。独立 `verify-shared-r5-group-parser-correction.json` 记录 actualRunnerPassed=true、originalDriverPassed=false、testsRerunToCorrectReceipt=false；这是解释已存在日志，**不是产品锚点修复或重跑过关**。

文档读取时，原先正在跑的三次 repeat receipt 已全部到齐。三次均复用 test APK SHA-256 `d680adc7ed80bf0f3548506545dda60a683bf241023de829abcb563523180e0f`，1,837,351B：

| 同 binary 运行 | 实际结果 | 原 source Y / generation |
| --- | --- | --- |
| `verify-shared-r5-repeat1` | `OK (1 test)`，driver true，32.9354s | 16→16；283→283 |
| `verify-shared-r5-repeat2` | `OK (1 test)`，driver true，30.4062s | 16→16；233→233 |
| `verify-shared-r5-repeat3` | `OK (1 test)`，driver true，31.2007s | 16→16；229→229 |

三次还保留原 source bytes、20→40页和测量窗 StrictMode0。它们只是同一二进制、同一 owned 场景的既有通过样本，不能覆盖 r4 的失败原因，更不能撤销随后 r8/r10 的真实正滚动位置失败。没有为这些样本变绿而修改产品，原失败 receipt 均保留。

## 正滚动位置持指：r8/r10 已证恢复后仍漂移

`verify-shared-r8-positive` 运行真实 `groupHeldFingerAtPositiveNearTopKeepsItsOriginalSourcePixelAnchor`，1项1FAIL；device receipt passed=false，native log SHA-256 `e51dbcb8784d593e9a3f9fdcd5c41abdb1815ed25d889cd13ff8c691a93f2b47`。输入从真实行内不可点击/不可长按的空白起步，起点不在系统边缘，手势后 scrollY=160，手指保持按下且加载已开始。原 source 仍是 `group-message:owned-row-0100`，原文及实际行身份不变，不是 first-visible predecessor 误判。

`group-positive-compensation.json` 记录补页布局使该 source 从-144临时移到6896，随后补偿7040px回到-144，generation52不变；这一次补偿本身成功。之后生产滚动继续：最终断言前同 source 为-88，实际漂移+56px，generation52→64。该阶段 `lastUpMs=-1`，UP 仅在失败后的 finally 清理时注入，因此不能用测试提前抬指解释。applied geometry 在中间时刻采到-100，最终 trace/精确断言为-88；两份观测时点分别保留，没有把截图中间值当最终值。

r10 对同一场景加 bounded method tracing 后仍为1项1FAIL，-144→-88。实际补偿仍先回-144，随后在未 UP 时继续移动，最终 generation62。证据在 `verify-shared-r10-trace-evidence/`，含32MiB配置、实际2,656,987B的 `group-focus.trace`（SHA-256 `7f9c5a428cd28bb15c1e5fd66813c416942f52e3cfb66ae739eb9fd54d77df0f`）及原 input/compensation/geometry/scroll trace。method tracing 对优化后 UI 方法的覆盖不完整，不能据缺少某方法就断言它没有执行，亦不能把该 trace 当完整写入调用链或已确定的产品修复点；tracing 本身会影响时序。该阶段已证的是**恢复之后的真实额外滚动破坏阅读锚点**；后续修正与同场景回归见下一节，不通过删除本次失败或借用 r5 样本关闭问题。

## 焦点因果对照、被动布局窄修与最终同源回归

r13的正常组保留 source100实际正文焦点与caret`0,0`，先精确补偿后再漂移+56px；单变量诊断只对该实际 TextView 调用 clearFocus，scrollY仍160、原选区仍`0,0`、没有把焦点转到其他正文，随后原 source精确保持-144且 StrictMode0。联合运行是2项1FAIL/1PASS，独立冷态复验也分别得到 baseline FAIL、control PASS。证据在 `verify-shared-r13-focus-evidence/*counterfactual*-page.json`、`verify-shared-r13-cold-baseline-*` 和 `verify-shared-r13-cold-control-*`。这是焦点参与额外滚动的因果证据，**清焦点从未作为产品修复**。

本机 SDK35 的 TextView.onMeasure 会为 movement 注册 preDraw；onPreDraw 可调用 bringPointIntoView，focused body继而 requestRectangleOnScreen，ScrollView可用 smoothScrollBy 执行 reveal。该已知路径与 source100首行被带回顶部、焦点对照及计算滚动采样相符，支持把修复限定在被动 layout-caret reveal。ART instrument/sampling 证据仍不具备完整 originating chain，不写成“已捕获整条实际调用栈”；r4那次+40px的全部动态调用时序也没有被补造。

正式5文件窄修保留既有群聊 anchor计算和 listener：Main在 row bind前开启 `HistoryScrollView.beginPassiveLayout(current,onSuperseded)`；`MarkdownBodyTextView` 只在 public `super.onPreDraw` 期间用 try/finally ThreadLocal 标记来源。只有有效 owner/render/scroll epoch中、同一实际 focused body、同一 selection和正文 revision 的 marked矩形请求才被延后。正文 revision在普通 onTextChanged中递增，检查为O(1)，没有为长正文在 UI复制或扫描全文。style走同一 MaiChatTypography body工厂。

令牌持续穿过全部 descendant preDraw，直到一次成功且布局稳定的 dispatchDraw自然结束，不增加用户 scroll generation。owner/render/attachment/正文 revision失效只静默结束；新触摸、按键、generic motion、显式未标记矩形、焦点或选区变化及相应 accessibility路径仍转发并使旧恢复失效。没有clearFocus、关闭text selection、隐藏Scroller访问、第二套历史引擎或为试验增加产品入口。

r14把精确checkpoint03落入正式WIP并构建上述`90392049…`业务 APK，同原plain positive槽实际1/0。held/applied JSON均为source100、`MarkdownBodyTextView`、isFocused=true、selectionStart/End=`0,0`，可见 body bounds仍`[50,143][670,371]`，原 source Y=-144→-144，generation52不变。最终测试进一步直接断言同一个实际焦点对象与原range保留，r16的`group-positive.json`记录`focusAndSelectionRetained=true`；没有用“失去焦点后不再请求”伪装成通过。

`verify-shared-r16-full-device.json`实际 exit0、passed=true，driver499.8482s，runner476.708s，所选16项0 failure/error；保存70个owned证据文件。选择为 SharedRules4、CodeFont1、指定CodeViewport1、AutomaticHistory4、typed retry1、ChatToolGroups3、PcParity2，共16项。它是同一最终 app/test输入的一次完整所选集运行，不是把首轮9、后续5与群聊单项相加。原 source/raw/layout≤1px、焦点对象/range、分页/取消及各测量窗 unfiltered StrictMode0均保留；正常300 before/after仍为前述`417294f7…`精确值。

独立低层 `HistoryScrollViewInstrumentedTest` 当前为4/5，不能并入16/0或称全部controls通过：

| 控制 | 实际 native 观察 |
| --- | --- |
| passive remeasure | scroll416→416，同焦点/range，superseded0 |
| explicit unmarked rectangle | 416→320，实际首行可见，superseded1 |
| changed selection | range`0,0→0,9`，416→320，superseded1 |
| descendant accessibility SHOW_ON_SCREEN | 416→320，superseded1 |
| real DPAD keyboard | unrestricted普通正控在guard启用前没有发生导航，故该fixture先FAIL；未据此判产品阻断或宣称键盘已验 |

键盘fixture作者正在增加真实ClickableSpan导航前提；该检查与最终source review仍待完成，不通过放宽原导航断言或改产品来抹掉当前失败。此处也未覆盖非空原选区的系统句柄续拖等全部选择生命周期。

## Creator SAVE：两次夹具修正后 r11 真机3/0

三项场景分别为真实3×2 PNG（有扩展名、无扩展名）和仓库自有1,683B MP4（无扩展名），都通过 mounted `AIAssistantPanel` 的真实 `MessageRowView` 媒体长按菜单执行“保存到相册”，再经真实 source read、生产 export worker 和设备 `ContentResolver/MediaStore`。没有替换 provider、人工写目标字节或手动发布 pending0。

- r7 原测试源码 SHA-256 `451d4a6adaaa2c932d8b0b6944c5680a61f5e395deed04c9ea9968992bd60f9b` 编译成功，3项都在菜单点击前 line159 失败。夹具错误要求原 row DTO 顶层包含 SAVE_MEDIA；实际 `MessageRowView.showMenu` 按被点击 Media block 的 SAVE 能力构造临时 selected DTO，再加入 SAVE_MEDIA。通过的 JVM SAVE 用例本来就验证 block 能力和实际菜单。该失败不证明产品不能保存；修正没有制造能力或直接调用保存方法。
- r9 使用 r2（源码 SHA-256 `6ad3f0866d07fe5c4173a03f9ab287508adb804ac45d5765aa73d6fa65ec2ede`）仍3项失败，均在菜单前 line170。已保存的三个 receipt 确认相同 UUID/source part、LOCAL_AGENT/READY、localRegular=true、正确 PNG/MP4 MIME、`[OPEN, SAVE, SHARE]` 和105/1,683B；错误是把同一隔离 App 文件的 `/data/user/0/...` 与 `/data/data/...` 别名按原字符串判为不同。原日志/receipt保留，不能把这次前提失败当作 MediaStore 业务失败。
- r3 不做路径字符串替换。先在 UI 读取真实不可变 Media DTO，在 instrumentation 线程 canonicalize 原 source、resolved file、Workspace 和该 UUID owned root，要求精确 canonical 文件相等、两者都是实际 Workspace 的直接子项、Workspace 位于该 owned root 内，并以 `Files.isSameFile`、worker byte length 和原始 bytes 再核物理身份。回到 UI 后复核同一 row/DTO，再执行真实菜单。canonical/stat/字节读取没有移进 UI，原 MIME/URI/pending/copy/source/cleanup 断言保留。

r11 的实际输入身份如下，不能只以 HEAD 代替未提交候选字节：

- `verify-shared-r11-save-build.json`：root HEAD `d320c3862cd9ed557decd2267a15848c15ccec40`，isolated、localUiAuth=false，build exit0；该测试源码 SHA-256 `dc3df12fabdfd87ec4c0f122b6a72b604b872811c2d235f4d3899e12c410c119`。
- `verify-shared-r11-save-test.apk`：1,856,342B，SHA-256 `f86f4819e395feec1333860bc6ad83f39c84aa4e896913475092bca711d95d1c`；业务 APK 仍复用前述 c8402a… 的 isolated301。
- `verify-shared-r11-save-native.log`：实际 `OK (3 tests)`，runner 9.373s，SHA-256 `433f014737fc94b1032af5fdf78d04b5a866d359fa2d6a11f3655aa4e6627f3a`。device receipt exit0、passed=true，27.0896s，三个 JSON 已取回。

| 实际场景 | 原文件/实际 URI 流字节 | 设备返回 MIME / pending | 原文件与保存流 SHA-256 |
| --- | ---: | --- | --- |
| PNG，`.png` 文件名 | 105B | image/png / 0 | `243137e490c2a068a539ca94c731de661371d82d78b0699ebd5ab9854c4349cc` |
| PNG，无扩展名 | 105B | image/png / 0 | 同上，精等 |
| MP4，无扩展名 | 1,683B | video/mp4 / 0 | `667f909c3285dc190f6893786843fcc75706914f3966987e4a7c78c8a0ad5c34` |

`verify-shared-r11-save-evidence/` 的三份 receipt 均为 assertionsPassed=true、sourcePreserved=true、samePhysicalFile=true、workersStopped=true，且记录 `cleanup=exact owned URI deleted`。无扩展名的真实 provider 为文件补上 `.png`/`.mp4`，测试只允许 UUID 原名及这个**精确**后缀变体。ContentObserver 仅唤醒查询，不读取或跟随无关通知 URI；所有 collection query 同时限定精确 UUID 名、owner=`com.kongshang.maichat.isolated`、创建时间不早于本用例、固定 Pictures/MaiChat 或 Movies/MaiChat 路径，并要求最多一行。没有图库枚举、LIKE/prefix query、全局相册读取或权限弹窗。

清理先结束本用例 Controller、等待本次新增的进程内 save worker，再按原相同谓词复核并仅删除该精确 owned URI；记录的 row ID 为1000001066、1000001068、1000001069，未删除其他图库内容。首次 published row 的 `_size` 仍记录0，这是 provider 异步 metadata 扫描时点；实际 URI 流已逐字节校验，不能改写为 metadata 全部 ready 或图库 UI 已验。正常300在 r11 的 before/after 仍为 `417294f783ff2a83b00766c2943fbdc5944d9a45516a74be81b56a55ca2154c5`，`normalDataReadOrCleared=false`。

## 明确验收边界

- 修复后实际 JVM14类84/0、最终所选native16/0已各自完成；独立低层controls仍4/5，键盘前提待验。不同suite、Save3与历史阶段不合并成一次不存在的全量运行，也不据所选16项宣称整个Android测试库全部通过。
- r5 的零磁盘结论限于真实较新方向手势预热后的指定测量窗。此前 cold OEM MediaTek TasksUtil/code-cache trace 仍保留；没有剔除堆栈后称全冷启动零 I/O。`localCreatorNativeSqlCovered=false` 保持，JVM owned worker/history 测试不替代真实本地 Creator SQLite 分页。
- r11 已验证 Creator 实际 MediaStore descriptor/保存流、typed PNG/MP4 MIME、pending0和精确自有 URI 清理；没有验证系统图库 UI 展示、全部 metadata/媒体扫描就绪、系统分享/FileProvider URI 接收、平台音频/解码与媒体 JNI 特定路径、完整 preview/关闭回锚或后台/旋转/账号生命周期。JVM官方 stream 端点本身仍不能替代设备路径。
- 无真实供应商模型请求、付费工具执行或真实 SDK 对外发送验收；retry native 主要验证 typed snapshot/宿主 UI 合同，不等于客户网络断流恢复实测。
- 正常300只作 APK before/after 校验保护；本源码检查点按已完成的84项JVM、16项业务原生回归及相册保存回执提交。额外键盘检查停在模拟事件送达/原生基准前置条件，独立夹具尚未纳入该源码提交，保留原失败证据继续核实，不把它报为通过。正常301的精确提交构建、静态审计和保数据安装另记后续回执。本轮未检查正常账号/聊天界面、读取系统剪贴板内容，亦未据此宣称正常用户数据/进程全生命周期已验。所有观测与截图限定 owned isolated source/window，原产品、fixture、driver 和冷态失败证据均保留。
