# Qt 普通 IM 历史只读应用本地库

日期：2026-12-09。平台：Windows Qt 桌面。Qt 产品基线由 Root 确认为
`a8ef`，取证时仓库 HEAD 为文档后的 `33a5`。完整提交、实际构建路径和最终产物
由 Root 集中核对；本记录不把源码检查或自有进程测试当作正常 App 实机验收。

## 可复现操作与预期

1. 使用自有 SDK broker，登录后返回同时含 C2C 和群的会话目录；刷新目录及重连。
   `getMessageList` 的实际 broker 请求必须为零，目录、头像、群未读仍正常发布。
2. 将 61 条自有群消息写入临时 SQLite，包含不同时间与同毫秒两组 keyset。
   SDK 历史回调保持不返回；首开、退出再进、ensure、目录刷新以及逐页上滚
   应只读应用库，依次保留 20、40、60、61 条，最后本地耗尽。
3. Host 的 `maichat_get_group_messages` 在 SDK 历史不返回时仍从本地首屏
   完成，返回第 42 至 61 条，不能等待云端历史完成。
4. 自有隐藏 Qt 层级加载完 40 条本地消息后退出并重进，全部 40 条仍在布局中，
   首尾 ID 都保留；原同一行像素锚点、更新手势与 owner ABA 控制保持原断言。

## 测试先行及实际 RED

以下结果来自 Root 执行的旧产品构建与测试，Qt 编辑代理没有执行构建、测试、
GUI、设备或 IM 操作。

- 首次编译未到 RED：AutoMoc 报 `TimSdkRemoteIMClientTest.cpp:336` 的
  `missing ')' in macro usage`。新增 raw JSON 中 URL 被 MOC 误解析；只改为
  内容相同的转义 `QStringLiteral` 后重编，未改变断言或产品。
  日志：`.cache/core-stream-failure-20261208/local-only-history-red-build.log`。
- 修正后冻结的 SDK 测试源 SHA256：
  `816F8C2164A00A9F6DA0324ACE3A1DE9F49C6CE72D6B543907FC842FA941A2DD`。
  旧产品实际 `historyRequests.size()` 为 1，预期 0，失败于第 347 行。
  Root 回报汇总为 2 passed / 1 failed，EXE SHA256 前缀 `e185dfbc`。
  日志：`local-only-history-sdk-red-native.txt`。
- 群控制冻结源 SHA256：
  `E28980C413A9C0738EAE55C5AADFC19FFAC0A5CC71C420610377CA84C00460BD`。
  两组数据都在本地首屏已准备后，因 held SDK 使 `hasLoadedGroupHistory`
  仍为 false，失败于第 206 行。Root 回报 2 passed / 2 failed。
  日志：`local-only-history-group-red-native.txt`。
- Host 控制冻结源 SHA256：
  `EFC75005A59A448B8594E4C57B7221B261AF1FD7B5C6D95873FB418C5C3E9F53`。
  旧产品等待 30.143 秒后返回错误，失败于 `!result.hasError()`；
  Root 回报 2 passed / 1 failed。
  日志：`local-only-history-host-red-native.txt`。

后三份日志同在上述 Root 取证目录。完整文件名、输入与执行产物的冻结回执由
Root 保存；本记录保留首次编译失败，不能将其计作业务 RED。

## 根因与实现范围

私聊页面原来已使用本地 reader，但 `handleConversationListPayload` 会主动启动
`RecentHistoryPull`，登录与目录刷新因此扫描 SDK C2C 历史。群首屏则有两套
完成条件：本地 worker 已读到消息，`hasLoadedGroupHistory` 和 Host 仍等待远端
SDK 页的持久化回执；本地耗尽还可按 SDK sequence 继续远端分页。

本次移除会话目录发起的 C2C 补拉、专用续页状态及仅为该路径服务的解码器，
移除群高层 SDK 历史 adapter 与应用远端游标、loaded、request 和 in-flight 状态。
群首屏、再进、ensure、上滚和 Host 复用原 `createSearchReader` / worker /
keyset；首屏完成与 `hasMore` 均来自应用库。群 sequence 仍用于实际消息排序、
去重和 ACK，没有删除或改为分页游标。

`FakeRemoteIMClient` 的旧 hold/count 仅是独立测试陷阱，不再覆盖产品接口，
其计数不能表述为当前群读取的实际 SDK 网络次数。SDK 层零调用证据来自
`FakeTimSdkApi::getMessageList` 与当前产品调用点审查；群/Host 的主要证据是
真实 SQLite 的完整数据、keyset、完成和耗尽结果。

Qt `MainWindow` 原本直接遍历完整 `app.groupMessages()`，没有隐藏的最近 20 条
显示窗口，因此没有重写渲染或给缓存更多和 DB 更多造第二种状态。新增读尽重进
控制验证 40 条仍全部渲染，原阅读锚点控制继续独立覆盖其几何与手势语义。

保留实时和 SDK 自动离线投递、metadata/工具帧入库、发送回执、已读、目录/头像、
明确删除操作，以及 Creator 的跨设备 session-sync。原远端补拉业务用例改为
SDK 投递、完整工具分片、旧账号回调拒绝和零主动补拉；没有 skip 或放宽原锚点。

## 当前验证边界

首次 GREEN 构建被真实链接错误阻断：`sdkConfigJson() const` 的定义与相邻历史
解码器一起误删，`connectToService` 仍引用它，产生 LNK2019。按 `a8ef` 精确恢复
原 SDK 配置和日志目录 helper，没有改调用或以空配置绕过。逐项比较基线与当前
成员函数后，TimSdk 只剩本次明确移除的四个历史补拉/解析函数，应用只移除远端
群分页函数；未发现其他无关成员定义被删除。日志：
`local-only-history-green-build.log`。该链接失败不计作业务 GREEN。

Root 随后完成七个目标的编译（退出码 0），首批焦点控制实际为 SDK 3/0、群 4/0、
Host 3/0。

独立源审又发现共享本地读取名额饱和的问题：前四群正在读取时，第五群的 ensure
被 admission 拒绝，空 completion 使 Host 丢失请求；其他读取完成后只补偿当前
选中的群，第五个未选中群一直等到 30 秒。新增自有空库先完成 startup handoff，
再写五群各一条真实 SQLite 消息，持有原 QueryPool，断言前四群 loading、第五群
尚未入队且 selected 为空。50ms 后释放读取门，要求 Host 在 2 秒内返回第五群原行。
该测试原始冻结 SHA256 为
`9B406EB0CFA698CCF52A6B9280887D1563585CF7C4F6ED238C1F8DEFCA356DF2`。
Root 实际 RED：2 passed / 1 failed，`!result.hasError()` 失败于第 433 行，
30.030 秒超时，EXE SHA256 前缀 `d20b01bc`。日志：
`local-only-history-host-cap-red-native.txt`。

修复只调整 Host 现有等待器：保留请求，在群状态更新或短定时回调时重新尝试
原 admission，不改变 selected，不新增池、队列或历史引擎。等待前捕获现有
query generation，等待中及返回前检查取消、来源代次和群成员状态；新 fixture
还覆盖取消与账号变更时及时终止且不读取第五群。Host 仍有原 30 秒等待上限，
25ms 定时回调只重试准入并检查取消，实际 SQL 保留原 worker 和 5 秒 deadline。
丢失来源的等待器不会因同名群重新出现而再次发起读取，也不改变其他共享读取。

Root 对同一 P2 selector 的三组数据实际 GREEN 为 5 passed / 0 failed（含 init、
cleanup），EXE SHA256 前缀 `bdd024bf`。释放名额后返回正确第五群行、取消等待器、
账号变更三种结果均满足原 2 秒上限及 selected 为空的断言。

Root 随后回报完整回归均无失败：

| 目标 | passed / failed |
| --- | --- |
| TimSdkRemoteIMClient | 49 / 0 |
| RemoteIMApplication | 78 / 0 |
| LocalMessageDatabase | 41 / 0 |
| GroupHistoryOrder | 18 / 0 |
| MaiChatHostTools | 33 / 0 |
| GroupAutomaticHistory | 6 / 0 |

GroupAutomaticHistory 使用 Windows Qt 插件运行自有隐藏控件层级，未调用 show：
原阅读锚点 Y=18→18，40 条已读尽缓存退出重进后全部保留。此结果不代表正常
App 的可见窗口或实体控件体验已验收。独立窄范围源审未发现新增已确认 P1/P2；
正常 `maichat` Release（OFF/OFF）最终构建退出码为 0。

上述执行与构建由 Root 完成；编辑代理只做源码、调用链和记录更新，没有运行
测试、正常 App、GUI 或设备，没有读取正常账号聊天。正常 App 尚未更新，后续
MainWindow 可见原生焦点验收的结果不包含在本记录中；不能由构建和 never-show
回归宣称正常产品或设备验收完成。

## Windows 原生焦点回归

Root 随后以同一冻结源重新链接 `main_window_layout_test`，使用 Windows 原生插件和
自有 Fake SDK/临时数据运行群创建收发、私聊旧页预取、切好友逐 Paint 三个生产界面
控制，含初始化/清理共 5/0。历史锚点 Y396→396，切好友末行八次 Paint 都为 Y573。
自有群截图 `qt-group-native.png` 已实际查看，文本、群名和时间位于正常消息泡内。
这次展示了自有测试窗口，没有连接真实 IM、读取正常账号或替换运行中的用户 App。

原始结果为 `local-only-history-mainwindow-native-results.txt`，测试 EXE SHA256
`40f3f848a6260a6b5daf77e866d357941ff0248d2d02af5db9b2b63f5453645c`。
包装脚本在测试结束归档时发生同名结果路径碰撞而返回失败；原始 QTest 5/0 与截图
均已写出，另存 `qt-mainwindow-native-recovered-receipt.json`。不把该包装失败记成
产品失败，也不把整个包装流程称为首次成功。没有为此重跑已通过的界面用例。

上述消费树为 `a8efcf6c` 加本次逐文件冻结输入；它不是仅凭 HEAD 就可复现的干净树。
正式产品源提交及正常安装包必须另核。当前 Windows 实际运行 App 仍为原 a8ef 版本。
