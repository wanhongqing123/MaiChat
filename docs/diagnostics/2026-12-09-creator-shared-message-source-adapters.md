# Creator 共用消息实体：Source 适配与 Windows 验证

2026-12-09，Windows 11 / MSVC 2022（工具集 14.44）/ Qt 6.12.0。
本记录覆盖普通 IM、Local Creator、Remote Creator 共用消息实体时的来源适配。
正常 App 构建、Windows wrapper、独立 profile、GUI 与原始回执由 Windows Root 执行；
本文作者没有另起构建目录、运行 GUI、安装或重启用户 App。

记录时主仓库 HEAD 为 `5bb9bd79b3564d3daa70cf05d6bf9bb29bb2ed3a`，下列 Source 修改仍未提交。
验证消费者复用 `.cache/r311/src` 与 `.cache/r311/build-msvc`，其 JSON 中的 `sourceHEAD`
仍为冻结消费者基线 `9fe466afa2a80e0b967315bf7faf898a76a99082`。
实际输入还包括逐文件固定的共享提交及 Source/test overlays；不能把它标成“只由该基线提交构建”，
也不能把当前动态工作树等同于某次已冻结测试输入。

## 用户操作与预期行为

1. 从创作中心打开本机会话，或选择已连接设备的 Remote 会话。真实 user/assistant 文本、
   工具、图片、视频、文件/PDF、语音、引用与权限呈现使用具体的 `ConversationMessageView`；
   Source 仅准备值和业务动作，不再绘制另一套消息卡片。
2. 流式文本更新原 part 的同一个正文对象；工具字段、附件状态、权限和时间使用窄更新。
   已完成消息没有旧的 `↩ 引用` footer 或“用时/复制”完成条；回复从共同消息菜单进入。
   同一消息仅最后一个实际可见 Source fragment 显示原始消息时间，不用当前时间或推理耗时替代。
3. 历史仍由同一个 authoritative backend 提供。Local 首批六个完整 owner、后续分批投影、
   近顶向上自动分页、单飞/取消/revision 与 message/pixel anchor 契约保持；Remote 保留原
   owner/slot/login、keyset cursor、请求代际及 completion fencing。方向与阈值只由共用
   `ConversationHistoryTrigger` 决定。
4. 工具披露后后台读取真实字段，保留单个 part、实际状态、分页与来源身份。
   展示不调用模型、不重执行工具，不因切页恢复而补发用户输入。
5. 附件 Pending → Ready/Failed、重试，以及晚到权限更新保持原 Row、正文、引用和时间对象。
   Remote publication JSON 只进入原鉴权下载 backend，绝不作为本地文件路径。
6. 同会话两个真实视频经普通 Host 打开原播放器，应能 Next 到第二片、没有第三片，并能 Previous 返回。
   音频使用同一个 `DesktopAudioPlayback` backend；真实五秒源显示 `0:05`，进度前进，切页暂停且位置稳定，
   返回不自动恢复，只有用户再次点击才继续。

导入的模型上下文仍是被动解码展示，不获取 live tool、SDK approval、回复或媒体交付权限。
本任务没有把内部 envelope 当成新 IM 消息发送或持久化。

## 来源、线程和身份边界

- Local `AgentController` 保持唯一 Agent/backend 和原串行 worker。history、metadata、controls、
  字段和显式视频准备都借用它；`HistoryRead` 是一次回执内借用的 prepared bundle，不是第二个历史库。
  已接受 mutation 与可取消 read 分开，原 shutdown drain、相关 owner/dependency revision 契约不变。
- Local/Remote 均保留真实 logical message ID、part ID 和 Source 顺序。容器可能有由真实 part 派生的
  fragment key，但不把 Core ID 冒充 SDK 服务器 ID。UI pointer/字段 cursor 等索引只属于其当前或 retained page。
- 普通工具使用 `ConversationToolPresentation` / `ConversationToolFieldRequest`，没有伪造 SDK canonical
  tool-card JSON，也没有空 renderer factory 或 Creator style flag。原 ToolCard/ToolGroupCard、Remote 工具组绘制、
  私有媒体/文件/PDF/缩略图/player/menu/preview 路径及 footer/reply resolver 依赖已由 Source 退役。
- `CreatorMediaProjection` 在来源 worker 检查 typed path、真实 receipt、工作区约束、文件元数据和发布资格；
  Row 继续使用共同图片/首帧解码与呈现。UI 不为 metadata、字段或整页 playlist 新增同步存储/文件扫描。
- Local `prepareVideoPlayback` 在原 worker 重新核对当前 owner/message/part，经真实 backend 的 40-owner
  keyset 页取得同会话媒体引用，按来源顺序准备已授权 canonical paths。Remote 使用当前鉴权 owner/slot/login
  的 payload 和原 download/temporary-image backend 结果，在后台核本地准备值；旧 account、owner、Row 或附件完成不能打开新页面播放器。
- `HostBinder` 只补 forward/preview/save，保留 Source 的 reply/permission/field/prepare 回调。
  Source 与 Row lease 经异步 prepare、联系人选择及选后检查；转发走普通 App sender，产生新出站 ID，
  不用 OS share、Core ID 的 SDK forward-by-ID，或历史投影期间自动发送。
- Remote permission snapshot 当前只有真实 `per_` ID，没有 owning message/part ID；独立共同 permission entity
  使用该真实请求身份，不按工具名称猜绑定。Local late permission 用真实 ID/choices 更新同 Row。
- `setOpenVideoCallback` 仅剩真实 Composer draft marker/预览消费者；其注入由 Mac 保留。
  普通已存消息媒体只用 HostBinder。确已无消费者的 forward-media callback 已删除。

相关实现：`MaiChat/desktop/src/agent/{AgentChatPanel,RemoteAgentPanel,CreatorMediaProjection,CreatorToolSourceDisplay}.*`。
共享类、普通 Host、App/DB 与平台底层由各自 owner 单写；本 Source 适配不新增独立 Agent 进程、RPC、MCP 或第三方库。

## 原始字段页与可读 receipt 投影

Local 字段仍调用原 `MaiAgent::readToolDetail`，Remote 仍调用原 `get_tool_detail`。
`input/output/error`、每次最多 4096 bytes、真实 revision、offset/nextOffset、total、UTF-8 边界、
account/owner/请求身份、Busy 后重读与单飞契约不变；不把渲染文字当原始 backend bytes。

退休的 Local ToolCard 曾提取 `exec_command` / `write_stdin` / `shell` JSON receipt 中的 stdout。
初次迁移只把 raw 页 `QString::fromUtf8` 后交给 typed 字段，漏掉了既有可读投影。
真实 owned trace 证明：完整回执 source/display 分别为 131/131 与 103/103，显示头与 source 头都是
`{chunk_id, exit_code, output:"first line\\nC:\\new..."}`；20k 回执为 20188/4096 且 `more=true`，仍显示 raw JSON prefix。
plain shell/error 两个对照通过，JSON 三个数据失败。原始失败保留在
`.cache/core-stream-failure-20261208/shared-readability-source-trace-{results.txt,json,log}`。

修复把既有 stdout/metadata formatter 移到一个普通 QtCore 值 helper `CreatorToolSourceDisplay`：

- 在原 worker 已取得的同一 canonical ToolPart 上准备最多约 12k 的可读初展预览、最多 4096-byte raw prefix 和原 size。
  只有真实字段页与该 revision/prefix/total 一致时才采用显示值；raw 页本身仍逐字节保留。
- 保留 stdout 的换行、反斜杠和尾空格，以及 chunk/exit/session/output-id 等实际 metadata。
  同一 formatter 也投影显式续读后完整的已加载 JSON。普通 read55、plain、错误文本与 retained-full-stdout 路径不改。
- 不为显示增加 getMessage、拉完整历史或补拉整个巨大输出；没有修改 Core store、raw cursor 或查询预算。
  初展 `<12500`、55 个未披露字段不物化实际输出、原 history input/output bytes 断言保留。
- 新增真实 prepared-store 慢 read → canonical `MessagePartUpdated` 修订控制；旧预览不能回灌，
  重新读取只显示 NEW，GUI storage reads 仍为 0。

`shared-final-business-regressions-results.txt` 的该轮原 receipt 五个数据均 PASS，包含完整 JSON、20k partial、
plain shell 和 plain error；它同轮还记录了下述 warm caller 音频失败，不能把那轮标成整组全绿。

## 两项真实播放 RED 与 caller warm 根因

保留 `shared-playback-contract-{build.log,build.json}` 的首次缺头编译失败：
test 直接包含真实播放器头，却未声明 `../Media/FfplayCompat`。修复只补既有 `maichat_ffplay_hosted`
正常 provider/include 依赖，没有复制头或构造另一个播放器；编译失败不算业务 RED。

之后正常依赖闭合下，原两个业务槽真实 2 PASS / 2 FAIL / 0 skip：

- `inlineAudioPausesWhenSwitchingSessions` 已找到真实 common Play 与 Source Row，但实际 `DesktopAudioPlayback` 为 null。
  断言在点击 OS fallback 前失败。
- `videoArtifactUsesCompactPlayBadge` 使用单一真实 MainWindow/Core backend、同会话两个真实 ToolPart/file receipts，
  从真实导航和 common button 走普通 Host，打开实际 FFplay 窗口后 Next hidden/disabled。
  fixture 没有调用 `setPlaylist`，也没有自造观察列表。

证据：`shared-playback-contract-red-{results.txt,json,log}`，EXE SHA-256
`acf0ae488552aaf0dce8d4d74b2e51fa4a95f336b99c90d74cfe3ce5eb5e71cf`。
Mac 随后提供正式 `002357c1d` 音频与 `VideoPlayback{attachment,playlist,startPositionUs}`/async prepare 接口，
Source 消费真实接口，不按草案猜签名。共用组件与普通 Host 的职责见同日
`2026-12-09-common-row-audio-and-video-context.md`。

该轮实际完整构建退出 0；实际视频双片 Next/Previous、receipt 五数据、lazy55、视频 draft 和 reply 通过，
但音频“返回 A 后手动恢复继续前进”仍失败，结果为 11 PASS / 1 FAIL。
`shared-final-business-regressions.json` 记录 EXE SHA-256
`2603af2f6da62d1745a505e6a5ac3fa9198b450cf1cf9c2b213e9e4c29368746`。

最小 owned trace 排除了时长不足和永久失去 owner：

| 点 | 时间 | 状态/位置 | owner qualification |
| --- | ---: | --- | --- |
| 返回 A，手动恢复前 | 1023 ms | Paused，145564/5000000 us，剩余 4854436 us | current=1，frozen=1 |
| 用户手动点击 | 1023 ms | Playing | current=1，frozen=1 |
| late warm 回执 | 1025 ms | Paused，位置不再前进 | current=1，frozen=1 |
| warm pageReady | 1026 ms | 仍 Paused | current=1，frozen=0 |

原 `Playing && position > pausedAt + 50000` 断言仍失败，未放宽。
证据：`shared-audio-resume-owned-trace-{results.txt,json,log}`，EXE SHA-256
`78a164d75125ef4f537f10ee77c33138b3d9f67ee0c79363955097576b69f049`。

根因在 Source caller：restore 已绑定一次，稍后的普通 warm metadata 又无条件调用
`rebindSharedMessageRows`，触发共享 `updateActions` 正常的 pause/旧 lease 失效。
修复仅把绑定收口到 open/activation 边界一次；普通 warm 内容只 updateText/tool/attachment/time。
真实 permission target/choices 变化仍显式重绑，没有可变 epoch 复活旧凭据、没有自动 play。

新的受控用例先用真实五秒 WAV、唯一 backend 的 metadata latch 卡住 A 的 warm read，
明确等待用户手动恢复且位置已前进 >50k，才释放 warm completion；随后必须继续 Playing 并再次前进 >50k。
同一 Row、activation lease 有效、旧 A→B→A lease 永久失效及 GUI0 都保持。
Root 原槽与强控制分别 3/0/0，完整 Creator 28/0/0：
`shared-warm-audio-caller-green*`、`shared-warm-audio-controlled*`、`final-warm-local-history*`。

## fixture 修正与失败原件

这些是测试前提修正，不是产品隐藏 footer 或放宽业务：

1. 44 处旧 footer proxies 改为具体 common Row 的真实 owner/part、实际 tail 几何和单处 inside time。
   原 pageReady、数量、I/O、source bytes、2px anchor、原对象复用、可见性仍保留。
2. 首轮 semantic legacy 为 13/4。batch fixture 插入 vector 为 first/tool/last，但 SQLite 实际
   `FROM parts ... ORDER BY id`，旧 `-first/-tool/-last` 规范顺序是 first/last/tool。
   71px 的真实 tail 是工具实体，不是多造的 timestamp 行。仅把 fixture tool part 改为
   `-intermediate-tool`（callId 不改），并硬核 SQL round-trip 顺序，保 `tail==last` 与 only-one-time。
3. user 分页 fixture 未指定 role，真实默认为 User，唯一实际 part 是 `prt_`+logical message ID。
   新 renderer 正确保留实际 part key；测试 item/anchor 改实际 `prt_msg_*`，owner/cursor 仍为 `msg_*`。
   focused 原四失败行 6/0、全 legacy17 17/0；见 `shared-legacy-sourceid-focused*`、`semantic-sourceid-legacy-history*`。
4. sent-video 原来在 Core finished 后立即查 GUI；Panel 此时仍排队读取 prepared bundle。
   owned trace 已证文件/part 持久化而 GUI 按钮仍为 0，改等待真实 GUI 投影后原断言通过。
   reply fixture 原来读取已不存在的 `messageId` 属性得到空 ID，现用实际 `logicalMessageId()`；
   不伪造 root sentinel，仍由真实消息菜单发送原 Core quote，draft 与 byte assertions 不变。
5. 新 Remote fallback 测试错误地投递 kind=`command_result`。正式接口实际是 kind=`event` 且
   payload.type=`command_result`；旧投递根本没进入 permission/control 回执分支。
   fixture 仅改成真实信封，保真实 owner/requestId、`ok:false` 且缺 error、可读中文、重试可用以及只发送一次。
   `final-warm-remote-history` 的 8/1 原件保留；`final-r3-remote-history` 已真实 9/0/0。

`shared-old-rich-contracts*` 的 10/5、`shared-readability-source-trace*` 的 6/3、
`semantic-rich-legacy-history*` 的 13/4 与上述所有 build/RED/trace 原件保留。
它们与后续 GREEN 分开命名，不能覆盖失败原件或把测试信封错误记成业务修复。

## 已落盘的最终回执与 hash

Root 复用正常 Release `maichat` 及现有部署/PE gate，已报告最终正常 App/受影响目标构建退出 0。
这证明可编译/链接及该构建运行时依赖闭合，不等于已安装用户 App、staging/ZIP 发布或真实账号验收。

关键 Source 工作树 SHA-256：

| 输入 | SHA-256 |
| --- | --- |
| AgentChatPanel.cpp | `e3824d72440f85cb15762c273a12d51721684176566af100dd7cf9c435e782e8` |
| AgentChatPanel.h | `6f66f7fbcb68d3ab9dfabf370ca1fb73e9ccc89226308b75378c1245ad79b1c9` |
| RemoteAgentPanel.cpp | `6deea3c94f9a0ef8c8b140d05a6eeda93925cf7112a8b9b9a59537f850c57503` |
| RemoteAgentPanel.h | `ba001607ce3855face9fd798cbab072d187467c6e4b98b1a53c2aef1e5b62a47` |
| CreatorMediaProjection.cpp | `9635c59eba85dfe3f1d6a3d3cc07a3b02c1a916f7e86fc5b880b785721461ad6` |
| CreatorToolSourceDisplay.cpp | `5b112131b3a58e538975906600642a35cf5479ac319c3d679845633e22a9ad0f` |
| CreatorAutomaticHistoryTest.cpp | `614957af44c9e1ca39210334abf2c57f430c8b678b64d43ec2c258f049888df7` |
| RemoteCreatorAutomaticHistoryTest.cpp | `9d44da19bf78276ac12d51af502f2232eb80e6abbf9671e56f08f488c444253b` |

重要 Native identity：

| 实际范围 | Qt PASS/FAIL/SKIP | EXE SHA-256 | 回执前缀 |
| --- | --- | --- | --- |
| Creator 全28 | 28/0/0 | `28b89116457bfb18a45f1c23002ea1d770b21c53ca059e585fda2ed2ee6da412` | `final-warm-local-history` |
| 原音频恢复槽 | 3/0/0 | `60f0a6778f0006d96c435b28389f193cfc988c9e5368d2e5a31c8a7993fa6928` | `shared-warm-audio-caller-green` |
| 受控 late warm | 3/0/0 | `28b89116457bfb18a45f1c23002ea1d770b21c53ca059e585fda2ed2ee6da412` | `shared-warm-audio-controlled` |
| Remote 全9 | 9/0/0 | `56a9062f87f99f43277666af3aad0594a0f057e192b9dee400c0bd3d6b658a83` | `final-r3-remote-history` |

这些都通过仓库 `scripts/run-tests-windows.ps1`、真实 Windows Qt binary、独立 owned profile 执行。
每个前缀的 `.json` 记录 command/退出码/秒数/binary SHA/profile/sourceHEAD/原始 Qt results 路径；
原始文本位于 `.cache/core-stream-failure-20261208/`，不是只引用 shell exitCode 或旧 exe。

最终 `final-warm` 前两组及 `final-r3` 续跑均已结束。下表列出已落盘的独立选集，
没有将不同 Source 的旧绿色拼成一个全量 AgentPanelSessionTest 结果：

| final-r3 已落盘选集 | 实际 PASS/FAIL/SKIP |
| --- | --- |
| Remote automatic history | 9/0/0 |
| Typed retry | 8/0/0 |
| Host actions | 6/0/0 |
| Shared Row controls | 45/0/0 |
| 真实 Core Tool backend | 3/0/0 |
| Group order | 16/0/0 |
| Ordinary IM worker | 58/0/0 |
| Local database | 41/0/0 |
| Host tools | 29/0/0 |
| MainWindow 选集 | 6/0/0 |
| Directory/drag 选集 | 26/0/0 |

最终13组选集全部退出0；前两组 shared rows 7/0/0、Creator 28/0/0，其余11组见上表。
同一最终 AgentPanel EXE `60f0a677…` 另跑旧历史17/0/0、旧富媒体15/0/0。
`final-rich-native-captures` 为8/0/0，重新采到 Windows QR live/replay、PDF、reply菜单/草稿、
两个真实源视频及正式 Host 的 Next/Previous；Root 已查看 QR、视频行和菜单 PNG。
所有截图来自 owned profile/临时媒体，未读取客户账号。

`final-rich-normal-app` 在同一43文件冻结输入上重新构建正常 Release `maichat`，退出0；
post-build windeployqt/正式 PE gate 通过：3 binaries、116 imports 与 Qt plugins。
仅回归测试首行注释改为正式用途后，`final-shared-formal-comment` 重编并重跑 shared rows 7/0/0。
原件日志、源 SHA、EXE SHA 和所有失败原件保持独立；未宣称 staging/ZIP smoke 或用户安装已完成。

## 验收与发布边界

- 本轮使用 owned 内存/SQLite 数据、临时媒体、控制 read latch、fake transport 或无付费动作的真实 backend。
  没有调用真实模型账号、执行真实客户指令或使用真实凭据；用户实际安装的客户 App 版本仍未知。
- 正常 App 编译、原 Qt/native component 的执行和用户正在使用的安装 App 是三个不同边界。
  未在本文宣称安装、停止/替换用户进程、真实 Tencent 来源/账号端到端媒体或正式 ZIP/staging smoke 已完成。
- Mac 组件后台 never-show 控制及其记录保持独立证据；没有运行 Mac Host GUI、原生视频窗口或重新安装/启动 Mac 用户 App。
  Mac GUI、a985 包和公开 5.0.6 原件维持原边界，本文没有改动或代替这些验收。
- Root 对最新 warm 增量的独立只读 review 无阻断；真实 source/target 变化仍作废 lease，旧 ABA 不会复活。
  本 Source checkpoint 直接提交 main；实际提交 hash 随独立交付回执给出，产物/客户安装仍须分开核对。
