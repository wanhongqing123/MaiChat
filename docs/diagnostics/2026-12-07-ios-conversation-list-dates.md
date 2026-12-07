# iOS会话列表的日期与时间

用户截图消息列表后明确：当天仅几点几分，非当天仅日期，不附时分或秒。范围为截图的私聊/群聊会话列表最新消息时间，不改会话内正文旁原完整时间、数据库时间或原始日期。

列表原来复用详情displayText，历史出现“12月4日00:04”。新增同一时间策略的conversationListText，仅两个latestMessage列表调用使用。今天HH:mm；同年非今天M月d日（昨天也为日期）；往年yyyy/M/d，按当前设备Calendar/时区判断日期边界。既有时间策略测试同时守住详情原格式及列表/跨年/午夜，真实Root自有四日期样本核对实际列表，未读取用户历史或联系真实SDK。

复用既有模拟器/DerivedData，正常版本4.0.4(247)，实际测试、实图、正常签名包及安装结果据实补记。原iOS246已装但锁屏launch未核的边界不以本轮重复描述替代。公开505和桌面运行App均不动。

实际验证：MasterChatStateTests/testTimestampTextMatchesDesktopDateRules 1/0，证据.cache/ios-list-dates-20261207/policy.log与policy.xcresult，覆盖详情旧格式、今日/昨天/历史/跨年及UTC+8午夜边界。真实Root列表UI槽两次1/0（bar-alignment的red-ui与green-ui），已查看四行实图：12:34、12月6日、12月4日、2025/12/7。测试仅自有四个日期样本，不冒称真实账号消息往返。栏位修复累计在同一247正常包中。
