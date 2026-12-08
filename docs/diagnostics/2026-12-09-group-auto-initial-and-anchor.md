# PC群聊自动入口、初始读worker与阅读锚点

2026-12-09，继cfb更早页worker检查点，保留已合入Host Binder/forward lease及draft-only视频预览接线。用户要求PC群聊也删除手工更早按钮，上滚自动读取并保持当前阅读位置。

群聊构造/新group的初始21行读取现在也安排到同一个private preparation pool、reader lease和控制接口；去COUNT并保留源keyset。首次缓存可在worker期间保持空/加载状态，完成后合并SDK/live已到的行，不覆盖它们。账号初始化导致旧首次页失效时按相同group epoch安全续读；共享预算释放会唤醒当前缺页的选择。

groupMessageScroll消费同一个ConversationHistoryTrigger，删除groupLoadEarlierButton。busy时保留一次真实上滚意图，实际local/SDK完成信号释放后继续；下滚/滑块按下/切页/连接改变取消旧意图。local完成另用Qt信号，未提前冒充SDK首次历史已加载，原普通group工具等待语义保持。

群聊行按真实groupMessageId增量插入/更新，既有正文和选择不随补页重建。恢复使用可见行ID+viewport Y，核对page、render与共享trigger的userRevision；后者只计真实有效输入，不复制wheel轴/修饰键策略。范围分批变化仍维持同一源，后续gesture或A→B→A使旧恢复失效，程序range/setValue不会自动再读。

## 实际检查

- group_history_order_test12/0，含初始reader实际owner0/worker>0。
- RemoteIMApplication58/0；shared trigger10/0，Ctrl/Shift/水平手势不会增加userRevision。
- 新group_automatic_history_test从普通conversationList打开自有61行group，不show窗口、不抓桌面。无手工按钮，真实up event使20→40，同一row/draft保留且不auto-drain。源锚点补页前后Y=18；更新后新向下手势保持新Y=-42；group→peer→group的旧恢复被page代际拦截。三data+init/cleanup5/0。

早期hidden fixture没有交付QScrollArea的resize，实际范围只有6而内容高13,384，因而出现3352像素的无效锚点观察。保留失败日志；改为交付自有真实resize事件，不手工写range，后观测viewport622×400、range2704→5784，才做上述同源像素断言。没有把这个fixture错误写为已证实的原生产品回归。正常Host构造会初始化其SDK运行库（日志含SDK/NTP），Fake IM没有建立SDK会话；不声称此测试没有加载SDK。

正常OFF/OFF maichat、MainWindow和Creator retry及相关目标编译链接通过；GUI目标未执行。证据在 `.cache/group-history-20261209/auto-final-build.log`、group-ui-{controls,trace,fixture,owner,final}.log、initial-worker-{group,app}.log、trigger-final.log。用户App/a985/公开5.0.6未动，原生手势/窗口验收仍待用户允许后执行。

仍未闭合：历史SDK页落库与相关group ingress写入尚有GUI线程路径；其他账户/联系人等旧同步存储路径也不在本提交声称全无耗时。此处不是“所有group SQL已后台”的最终验收；后续按同一存储核心继续迁移，不能另造持久化引擎。
