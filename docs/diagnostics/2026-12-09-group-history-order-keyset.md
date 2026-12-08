# PC群聊本地页顺序与独立游标

2026-12-09。Windows协作者提供cache-only自有fixture，Mac owner读完整源后注册为正式无界面测试。QCoreApplication、临时SQLite、断线FakeRemoteIMClient；不触发真实SDK、模型或GUI。测试先走真实DB，再走真实App，未对错误结果在fixture内排序。

旧实现实际4 pass/4 fail：61条消息最近42..61，DB正确返回22..41升序，但App逐条prepend变成41..22；显示首行又被用作下次DB边界，计数走20→40→41→61，且最终顺序错误。同毫秒和不同时间两组均失败，不是静态推测。

本检查点先修复数据正确性：DB页使用pageSize+1判定hasMore，不再对初始页另跑COUNT；原始连续DB页推进独立(createdAt,id)游标。新页合并后按既有groupMessageLess排序，不能由显示首行或零散roaming行推进DB边界。本地页也不再修改SDK beforeSequence，避免跨过本地缓存与远端消息之间的缺口。

同六个数据控制全过后，再加零散最早roaming行控制，正式group_history_order_test最终9/0。原App整套56/0回归。证据在 `.cache/group-history-20261209/order-{red,green}.log` 与application-order-regression.log。这里只证明顺序、keyset与去重进度。

群聊自动滚动入口、I/O worker、初始页及SDK历史持久化、取消/owner/锚点仍待后续迁移；当前不把同步查询检查点说成后台分页已完成。MainWindow Host Binder小范围由Windows协作者按授权接线，本检查点未改其两源。a985及运行用户App未动。
