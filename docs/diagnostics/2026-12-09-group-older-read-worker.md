# 群聊更早本地页的共用worker读取

2026-12-09，继a381顺序/keyset检查点。普通群聊loadEarlierGroupMessages新增拥有线程完成回调和取消token；本地更早页共用私聊messageQueryPool、原数据库shared lease、独立reader、五秒deadline及history总四请求预算。SQLite连接创建、索引读取、DTO解码和reader关闭均在worker，只有有界页合并在App线程。

LocalMessageSearchReader新增groupHistoryPage；底层group SQL/decoder由原DB普通接口与worker共用，取消/progress/busy控制也与private historyPage复用同一controlledHistoryRead实现，不建立第二个分页引擎。DB keyset与SDK beforeSequence保持独立。

完成前核对取消、deadline、account/query/connection、group membership epoch及原游标。SDK请求增加自己的serial，账户重连清除旧flight后，迟到旧请求不能删除新flight或写入旧源。这里仅收口SDK交付身份，未声称SDK历史落库已搬出GUI。

测试复用同一个OwnedHistoryOpenProbe头，未写新计数器。自有group实际xOpen显示owner0/worker>0；阻塞真实pool时GUI心跳前进。worker已完成SQL/DTO、GUI回调仍排队时，改变保留对象的account或取消，旧页count0/error准确，recent42..61及游标仍有效。group顺序/keyset/roaming加两个worker控制最终11/0，App58/0（另含两种SDK迟到account/membership控制）、DB40/0、Host29/0。没有把阻塞在读前的取消冒充已捕获结果拒绝。

正常maichat和MainWindow目标编译链接成功；没有执行GUI或用户App。证据在 `.cache/group-history-20261209/async-*.log`。测试driver只等待真实异步完成，保留原完整ID顺序/页数要求。

明确剩余：群聊ctor/upsert初始页、SDK历史持久化、去手工按钮与自动入口、用户/owner锚点还未在本检查点完成。MainWindow Host Binder由协作者独立提交后再接UI，不能用本检查点称“PC全部后台自动分页”完成。a985冻结原件及运行App未动。
