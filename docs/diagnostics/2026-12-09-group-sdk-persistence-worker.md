# 群聊 SDK 与实时消息的后台持久化

2026-12-09，基于 `93f7485dd`，继续补齐群聊上滚分页的存储边界。复现操作是在自有 SQLite 群历史中接收 FakeRemoteIMClient 的群消息；预期 INSERT、回执主键替换和群元信息修改不执行在界面线程，SDK 页保存成功后才报告完成。没有连接真实 IM 或模型，也没有操作用户桌面。

## 定位与实现

正式 owned SQLite trace 的旧源观察为 owner INSERT=1、worker=0，用例失败。早期观察器直接比较临时目录别名，得到两边均 0；规范路径修正后才获得上述有效证据，原日志保留。

群消息写入现在进入同一个串行 persistence pool，数据库 lease 在接收时保留。后台以既有 LocalMessageDatabase 的 SQL 打开独立写连接，不 CREATE、不迁移，打开前后核原连接的文件身份；不让后台事务借用 GUI 的原连接。SDK/history、实时 ingress、发送、ACK/echo 主键归并、群 metadata 更新/删除共用这一入口。已接受的写入即使账号离开也完成在原文件；发布仍核 account/query/connection/group epoch，取消的历史页不补回界面。

一个 SDK 批次使用一个事务，失败不留下部分 INSERT 的成功回执。新插入 ID 由实际数据库结果决定，重复 part/重复投递只增加一次未读；首次历史读取碰巧先显示了新行，也不会取代该持久化回执的未读归属。ACK 与已到达 echo 冲突时保留 SDK sequence。SDK single flight 延续至持久化完成，失败不推进 loaded/SDK cursor，并通知失败状态。

## 验证与边界

同一实际 INSERT 观察点变为 owner=0、worker=1。暂停 worker INSERT 后 GUI 心跳仍前进；切换保留对象的账号后释放 worker，原文件增加一行，新 UI 不出现该行或未读。SDK 页在该暂停点不提前 ready，同一请求仍单飞；SQLite 拒绝存储时 loaded=false、无消息发布、无成功完成。另有第二行失败的整批回滚、成功后完整插入、再次重复为空插入集合的真实 SQLite 控制。

相关回归：group_history_order_test 16/0、RemoteIMApplication 58/0、LocalMessageDatabase 41/0、group 自动上翻 owned 控件 5/0；Host 工具回归 29/0。正常 OFF/OFF maichat 构建通过。证据位于 `.cache/group-history-20261209/sdk-*.log`，其中保留最初两个同步时序断言的失败；它们仅改为等待真实持久化回执，原 ID 顺序、未读数、重启持久化要求均保留。

自动上翻控件测试没有 show 窗口，正常 Host 构造会初始化其 SDK 运行库；不声称未加载 SDK。没有运行原生 Mac GUI、App smoke、安装或替换用户 App，a985 冻结包和公开 5.0.6 原件均未改。原生目标平台体验仍待已有用户确认，不把后台用例代替实际手势验收。

本提交未宣称所有启动 I/O 已迁移：构造时群列表 metadata SELECT、账号/联系人预览和其它私聊旧同步写入仍是独立待审范围。这里收口的是群消息页的初始/更早读取，以及 SDK 与相关群持久化路径。
