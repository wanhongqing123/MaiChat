# Android 上滚自动读取历史

需求：普通私聊、群聊和本地/远端 Creator 不再提供“加载更早”按钮；用户向较早方向滚动并接近当前页首时，后台补入有界页面，保留当前消息及像素偏移。不得以隐藏按钮代替读取，不在 UI 线程查询历史数据库、读媒体元信息或解析 Markdown。

本任务从 `871d871f8637b5395802bb221321102397bc07ed` 开始。Root 持有 Gradle/ADB/安装及版本操作；本端仅修改约定的 Android controller/panel/list、相关测试及此记录，未构建、操作设备、修改版本或提交。Markdown/JNI/CMake、共享 Core、Qt、iOS、暂停 Skill 和用户运行 App 不属于本端修改范围。

## 原调用链及有效 RED

- 私聊 MainActivity 原监听器只有 `TOUCH_SCROLL && first == 0 && hasEarlierMessages` 才扩窗口并读取，SQL 已耗尽时，内存中窗口外的旧行不可达；重复滚动也可能在展示尚未准备好时把窗口从 20 连增至 60。controller 已在 IO worker 读取 20 条，但 initial 请求没有 single-flight，离开 peer 也未撤销旧页。
- 群聊仍插入“加载更早群消息”按钮；更早窗口和数据库页均依赖点击。原恢复使用整棵内容高度差和延迟 post。
- Creator 使用 header Button，`onScroll` 为空。controller 的 local 20 / remote 8 条真分页已在 worker；旧 Panel 按请求开始时的锚点 post 恢复，只核 owner。

Root 实际运行并保留 `.cache/android-shared-markdown-history-20261208/`：

- `red-unit-results` 原 14 项中，Remote 2 个、Group 2 个及 Creator 两个 header 是有效产品 RED。私聊三项先后暴露 ShadowActivity 继承、缺少实际 contact、ShadowAbsListView getter 三个 fixture 问题；Creator 另外四项也使用了错误 getter。不能把这些 fixture 失败写成产品 RED。
- 私聊 `red-private-r4-unit-results` 修正 fixture 后实际 2 FAIL / 1 PASS，差异为缓存窗口 20/预期 40，以及 held presentation 期间 60/预期 40。
- Creator 使用正确 getter、Root guarded 临时消费旧 871 Panel/Controller 后，六项均实际失败；finally 按原字节和 mtime 恢复候选。
- 首轮候选后，私聊、controller、群聊已有八项通过；Creator 仍有三个首次方向判定失败。按真实 XML 定位为首次手势前没有收到 onScroll 基线，产品改为在 TOUCH_SCROLL 开始读取真实 viewport，不修改预期。
- `red-group-live-r3-unit-results`：Im 3/0、Remote 7/0、Creator 6/0；Group 三项只有 live append 挤出正在阅读的首行这一项实际失败。随后新增 groupWindowStartId，保持已读窗口首消息边界；后续 49 项实际回归已包含这条原断言并通过。
- 元信息三项以旧 871 Controller/Panel 重放均为真实 FAIL，finally 原字节/mtime 恢复候选。Root 随后 `green-r4` 实测 history19、Markdown6、DisplayFiles3、MediaCard9、Artifact10，合 47/0/0。
- 补充两项 adapter 已应用但普通 layout 尚未恢复的定点；`red-pending-r5` 两项各 1 个真实 FAIL，分别为私聊窗口 60/预期 40、Creator 请求 2/预期 1，零 error/skip。随后仅新增 pending-RESTORE 查询及请求门禁，不修改原断言；`green-r5-unit.json` 实测最终 49/0/0。

## 当前实现

私聊先按 20 条扩展已有缓存，再读取下一 SQL 页。方向从真实手势开始位置及随后 first/top 变化计算；未发生向旧方向移动的程序布局/向下滚动不请求。single-flight 保持到 Markdown worker 准备和最新一次 UI 发布结束。

controller 沿用既有 IO worker 和稳定时间/ID 游标。account/request/clear epoch 与可撤销 token 拒绝旧结果；离开 peer/group、换账号、销毁和接受清空时撤销 token。未开始的旧读不再开库；已经运行的有界 SQL 不强行关闭其共享连接，返回后重核归属。群读取异常会释放 loading 状态，允许后续独立请求。

群按钮整段移除，上滚接近页首先扩缓存，再走后台 20 条页；新 live 行不能挤出 groupWindowStartId。按当前可见原消息 ID/像素位置，在正常 layout 中恢复；owner、视图、render/scroll generation 防止旧恢复覆盖新手势，不再以全内容高度差定位。

Creator local/remote 共用上滚触发，不创建 header。请求、worker/网络、Markdown 准备和展示共用 in-flight 生命周期；锚点在实际发布时读取，期间的新滚动优先。clear/session/account 与准备/滚动代际令旧回调失效；恢复在 ListView layout 内完成。新增页及当前视口的 Markdown 仍由既有 preparePresentations worker 处理。remote 普通 SessionReads seam 与生产 sync 走相同的 ticket/epoch 检查。

富媒体采用每个 State 的不可变 DisplayFile 映射，不增加第二缓存或库。既有 publishState worker 在深拷贝的 UI 快照上准备路径归属、regular/bytes；原生 part、持久库及模型输入 JSON 不增加 hint。来路 displayFiles/_displayFile 在 UI 副本中清除，remote 不产生本地文件授权。历史 image/video/media/diagnostic bind 只读投影；文件卡仍使用原 ArtifactThumbnail 后台 resolver。未变化的 composer 附件托盘复用原视图，分页不反复触发原路径检查。显式导入、点击预览/分享仍保留原权威校验，本任务不宣称整个 App 的所有文件操作均已迁出主线程。

## Root 实际 JVM 与隔离原生验收

Root 串行执行的八类 JVM 测试为 Im 4、Remote 7、Group 3、Creator 7、MarkdownRenderer 6、DisplayFiles 3、MediaCard 9、ArtifactThumbnail 10，合 **49 passed / 0 failed / 0 skipped**。覆盖 pending restore、clear/owner/peer 撤销、live append、worker 与不可变文件投影、原消息 JSON 精等、remote 伪造 hint 及既有媒体卡/文件缩略图；不把这个选集称为全部 Android 测试。原始 XML 和每次非零尝试继续保留。

AutomaticHistoryInstrumentedTest 复用 debug-only MarkdownPresentationTestActivity 和未启动生命周期的 MainActivity factory。仅 `.isolated` 且未鉴权账号允许运行；IM/群各以唯一自有 SQLite 120 行、真实 IO worker 和实际窗口手势验证 20→40，队列 latch 检查 single-flight/更新的阅读锚点，预热后用主线程 StrictMode 观察历史阶段磁盘访问。Creator 使用真实 Panel/Controller/native 初始化及普通只读 SessionReads，验证 remote 8 条补页；不提交 prompt、写命令或付费模型请求。PNG 使用本任务 Window PixelCopy，证据目录唯一且由 Root 收集。

Root 在 PKD130 / Android 15 上构建并安装 `com.kongshang.maichat.isolated`，普通 App 未更新。前一检查点使用同一份 green app，仅替换 test APK：

| 产物 | 字节数 | SHA-256 |
| --- | ---: | --- |
| green.apk | 1754842316 | `90dded96594e2c0386f166b64208baac448709166b71559f97937bdaf8cd1c7d` |
| verify-r2-test.apk | 1817925 | `74464bf4bba94e616ce6e9c1eef1b9771e795293b9631c1fdfc9ac8a32190e8a` |

两次构建退出 0，暂停 Skill 已恢复。`green-build.json` 保留 app 构建的 `b22e40386a8f4876e54db3a9a308160cfea4c9fd` 基线与本轮 WIP `sourceRawSHA256`；`verify-r2-build.json` 另保留 test-only 重编输入，不借该回执声称 app 已随最新工作区更新，也不冒充已提交的最终源码。隔离包当时 versionCode 为299，不把它标成正常300。

首轮冷手势的三个 history 场景都已先通过 rows/anchor/read/commands，最后各记录三条 DiskReadViolation。完整未过滤栈定位到 MediaTek `TasksUtil.isFlutterApp → ContextImpl.getCodeCacheDir/ensurePrivateDirExists/File.listFiles → ScrollIdentify.onScroll → ViewRootImplSocExtImpl.hookMotionEventPerfHint`，不是业务 SQL/文件绑定。原失败和 `verify-evidence/*strictmode.json` 保留，没有过滤栈、删除观察或放宽零违规断言。

test-only r2 在同一 owned Activity/list 的最新端先做真实“较新方向”手势，保存并恢复 message/pixel anchor；rows、requests、draft 均逐项断言不变，再 stable 后启用 StrictMode。**三个场景 3/0/0，AndroidJUnit 计时 37.095 秒**；测量窗口三份 StrictMode JSON 均为零违规。私聊、群聊各实际 SQL 120 行并从 20 增至 40；Creator remote 按 8 条从 20 增至 28，保留较晚手势锚点及未发送 draft，写命令数 0。该结论限定在 OEM 冷首手势分类预热后的历史窗口，不声称冷启动首个手势完全没有 OS 磁盘开销。

`verify-r2-evidence/` 保留 warmup/StrictMode/业务 JSON 及前后 PNG；本端读回 JSON并查看三个 after 窗口，正文连续可读、无“加载更早”控件。像素位置由原断言比较，不能仅凭图片宣称数据完整。原九槽批次的 driver 240 秒超时依旧记为失败；其子 `am` 后来完整结束为 Markdown/font/viewport 六通过、history 三失败，另存 `green-native-completion.json`，未把晚到结果改称首轮全绿。

正常 App versionCode 299 的 APK SHA 在前后均为 `a157829594fef104c8f5e367cefb1edf01dc8cbd3081c7cfa0fc9be32aac1edf`；未读取/清空正常账号、聊天或系统剪贴板。Creator native 场景仅为远端只读页：已核 JNI/普通 bridge 只有 create、只读查询和会派发模型的 send/steer/enqueue，没有安全普通 append/import 种入入口；本地 Creator 真实 native SQLite 分页明确未验，不为测试新增生产入口、不直写原生日志格式。未把 owned 组件验收称为正常 App、双账号或实际跨设备端到端验收。

## 300 累积复验

`retry-green-build.json` 在695f0cf8基线加逐文件冻结的Android工作区上生成version300隔离包。
本轮三条history场景再次实际通过，同一套最终10个native方法全部通过；外层360秒driver先超时，
runner360.618秒正常结束，保留两份独立回执，不声称外层driver成功。
`retry-green-native-completion.json` 收41件实际PNG/JSON；history仍为相同owned数据库/手势/锚点/
OEM预热后零StrictMode违规边界。正常299至此仍未替换；正常300安装另记录，不扩大到本地Creator native SQL、双账号或系统剪贴板。
