# 自有历史读取VFS探针的平台路径观测

Windows协作者实际跑普通IM应用回归得到54/1，唯一失败为workerOpens>0；清空、心跳等业务断言均过。旧观察器将SQLite xOpen的UTF-8路径直接strcmp到QFileInfo canonical路径。这个观测不能把“未匹配到”直接推为“业务没用worker”。

本提交只改测试：记录自有fixture期间MAIN_DB打开的实际raw、normalized、owner/worker和matched；报告包含fixture input/canonical/normalized。即使断言早退，等自有pool退出后也保留记录，不延长VFS对象的错误生命周期。无真实用户库扫描。

比较仍是完整路径精等。先识别file URI，再清理平台分隔符和点段；仅Windows采用case-fold及本地盘/长路径前缀的等价拼写，POSIX保持大小写差异。补纯字符串控制，确保不同目录不能因同名数据库匹配。未改产品文件打开/身份/取消逻辑，不是安全路径校验的新规则，也没有放宽owner=0、worker>0或skip Windows。

Mac重构建后应用整套56/0，最终同binary定点4/0；实际raw为/private/var/.../async-history.db，normalized与canonical一致，thread=worker、matched=1。证据在 `.cache/shared-message-layers-20261208/vfs-observer-*.log`。Windows实际raw形式和定点复验仍待协作者消费本单测试源提交，若仍有8.3/junction等差异按保留记录再判断，不在Mac代报通过。旧Windows54/1失败保留。

没有执行GUI、替换用户App或改变a985冻结产物。
