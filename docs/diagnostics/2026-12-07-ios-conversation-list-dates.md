# iOS会话列表的日期与时间

用户截图消息列表后明确：当天仅几点几分，非当天仅日期，不附时分或秒。范围为截图的私聊/群聊会话列表最新消息时间，不改会话内正文旁原完整时间、数据库时间或原始日期。

列表原来复用详情displayText，历史出现“12月4日00:04”。新增同一时间策略的conversationListText，仅两个latestMessage列表调用使用。今天HH:mm；同年非今天M月d日（昨天也为日期）；往年yyyy/M/d，按当前设备Calendar/时区判断日期边界。既有时间策略测试同时守住详情原格式及列表/跨年/午夜，真实Root自有四日期样本核对实际列表，未读取用户历史或联系真实SDK。

复用既有模拟器/DerivedData，正常版本4.0.4(247)，实际测试、实图、正常签名包及安装结果据实补记。原iOS246已装但锁屏launch未核的边界不以本轮重复描述替代。公开505和桌面运行App均不动。

实际验证：MasterChatStateTests/testTimestampTextMatchesDesktopDateRules 1/0，证据.cache/ios-list-dates-20261207/policy.log与policy.xcresult，覆盖详情旧格式、今日/昨天/历史/跨年及UTC+8午夜边界。真实Root列表UI槽两次1/0（bar-alignment的red-ui与green-ui），已查看四行实图：12:34、12月6日、12月4日、2025/12/7。测试仅自有四个日期样本，不冒称真实账号消息往返。栏位修复累计在同一247正常包中。

## 248顶部标题跟进

用户22:06真机截图要求去掉列表最上面的“消息”两个字。仅删除HeaderView中心AppPageTitle，保持右上加号44pt操作、54pt顶栏及分隔线；不改底部消息Tab、会话名称或其他页面标题。操作预期：列表顶部中心留空，右上加号仍可使用，返回过程上下线保持247位置。累计正常版本4.0.4(248)，继续复用相同构建目录及两现有日期/栏位UI槽，无新增平行实现。

248模拟器：testConversationListShowsTimeTodayAndOnlyDatesForHistory及testIMBarsAlignAcrossInteractiveBackAndKeepDraft共2/0，build248-ui.log与xcresult。已查看实际日期列表图，顶部中间无“消息”，右侧加号保持；四日期仍按约定显示。几何仍top113/bottom832，完整返回与缓存草稿通过，不扩大为短滑取消辅助功能树已解决。

248正常Release构建成功，deep/strict核签0，EXE99768944字节/SHA256 050cc1f2244c54b732fe6c26a5debb274243c78204612c9a73ea8426d3f874ab，产品481dddfa9。首安装45秒超时；第二次延长180秒，但结束于CoreDevice3002/IXRemoteErrorDomain6 Connection interrupted，设备一度从connected变connecting。随后读回仍247；原失败日志保留，不把签名包或模拟器图称作248真机已装。继续同包数据保留安装，不卸载、不改用户数据。

连接证据：本机idevice_id -l无USB设备，CoreDevice details实际transportType=localNetwork、tunnelState=connected（device-connection-248.json）；不能把available/connected当作USB已识别。已请求用户将数据线连到当前Mac、解锁并确认信任，后续仍等实际安装/版本读回，不将247成功回执借给248。

第三次同包安装180秒再次超时；final应用列表实际仍4.0.4(247)，所以本轮248暂未安装成功。所有原失败回执、正常248包与小证据保留，等待USB恢复后继续数据保留安装，未卸载或清空旧App。

## 248真机覆盖安装完成（2026-12-08）

用户再次要求安装并接入iPhone。本轮原LAN任务在连接切换时收到CoreDevice3002/IXRemote6中断；原日志install-248-resume保留。设备随后明确读到transportType=wired，idevice_id可枚举目标UDID。重新核对正常Release4.0.4(248)签名/EXE SHA与本条上文精等后，使用同一正常包有线覆盖成功（install-248-wired.json/log），未卸载或清空数据。源481dddfa9，非桌面506的源码/产物。

安装成功后首次应用读取/launch遇CoreDevice4000连接失效，间隔5秒重读恢复，未再次安装。readback-248-wired-r2实际读回4.0.4(248)，bundle目录6EBEF9E4-3F09-4DBD-8334-75C489836C87/MaiChat.app；无测试参数正常launch成功，PID24599，先后两次间隔至少6秒的进程路径与新安装目录一致。source/signature/install/readback/launch/process原始回执及normal248-proof.json保留。

已查看设备截图：用户同时使用其他App，重新激活MaiChat时抓到切换中列表，顶部中心已无“消息”，加号及当天时分/历史日期显示保留。未把其他App画面或切换中截图称为完整MaiChat前台/返回手势验收；含无关前台内容的本轮三张自抓图查看后已清理，没有提交或外发。正常版本安装及稳定进程已闭合；完整栏位/草稿/日期交互仍以上文实际模拟器2/0与实图为验收范围，不冒称真实双账号网络重发/全套手势均在真机重跑。本轮完成此前248待USB安装事项。
