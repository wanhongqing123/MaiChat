# MaiStudio 同一轮多条回复共用首条时间

2026-12-29 北京时间 00:11 至 00:17，基线 f623edf41，修复 27f6e660f。现场为 iPhone 工作站消息页，多条不同阶段的回复均显示“昨天 23:20”。

## 复现与定位

电脑发起一轮任务。使用内存账号与消息服务，先发第一段，第三分钟先投递下一段的第二片，第四分钟补齐第一片，第十五分钟发短终态，随后重投第一条并在一小时后重新登录。预期显示各条接收时间，保留同一轮位置和七天期限。

修复前，studio-public.js 的 append 对电脑主动回传的正文重复写入本轮首条 created。测试返回相对时间 0、0、0 毫秒。修复后改为每片记录服务端实际接收时间，正文拼齐时才可见，输出 0、240000、900000 毫秒。重试不刷新时间，终态不延长保留期。历史中已经丢失的时刻不推算、不改写。时间精度仍为分钟，同一分钟或断网后集中上传的回复可能显示同一时分。

## 验证

- services/auth 下 node --test 通过 420 项。STUDIO_TIME_SAMPLE 指向临时 JSON 运行 node --test --test-name-pattern='desktop history keeps' studio.test.js 可导出合成回包。
- 将 STUDIO_PUBLIC_PAGE 指向该回包。iOS 的 scripts/test-studio-inbox.sh 分别用默认夹具和服务回包运行，验证两次登录的消息时间、条数和内容。另在临时测试中使用同一份 Swift 收件实现和 RemoteIMTimestampTextPolicy，将样本整体平移至昨晚 23:20，得到“昨天 23:20、昨天 23:24、昨天 23:35”。这些是模拟时间。
- macOS Qt 6.12.0 离屏运行 MainWindowLayoutTest::studioPublicHistory，Android JDK 17 运行 StudioInboxTest.publicHistoryIsReadOnlyOrderedAndBoundToOriginalGrant，均接受该回包并通过原有读取、排序和隔离断言。
- 本次为服务端代码及测试变更。未读取线上消息、未部署、未安装真机或核验真实消息界面。
