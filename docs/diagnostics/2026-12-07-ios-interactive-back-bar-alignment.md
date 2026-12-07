# iOS返回手势中的上下分隔线

用户19:51截图，原生返回中列表与聊天同时可见，上下横线各有错位；日期列表需求继续保留。复现：从普通IM列表进入聊天，右滑到约30%并停留，取消及完成返回；预期两页页头/底栏的分隔线Y一致，短草稿及阅读/导航状态保持。

源码证据：列表header固定54pt，私聊header按钮34+top8+bottom10=52pt。底Tab控制44+top10+bottom12=66pt；输入栏占位文字参与ZStack测高（行高+上下26），可能把本应44pt的空输入框撑大。先用模拟器专用无绘制bounds探针取得正常布局RED，真实UIKit手势录屏另看；不往真机/Release加入可访问分隔线或诊断入口。证据`.cache/ios-bar-alignment-20261207/`，复用既有模拟器及DerivedData。

实际RED日志`red-ui.log`：日期列表槽通过；栏位槽读到chat_top111/list_top113，按0.5pt要求失败，已复现2pt页头差异。失败后的xcodebuild在测试已结束后长时间未完成结果包，Info.plist未落盘；已先SIGINT再仅终止本任务旧xcodebuild，保留stdout、录屏和不完整结果目录，不称其为可正常读取的xcresult。后续测试加collect-test-diagnostics never，避免重复等待非产品的诊断收集。

实现共用RemoteIMBarMetrics.headerHeight54；聊天页头改为54，列表保持54。输入框占位改overlay，不参与输入控件测高；空输入与底导航共用44pt基本控制高度，加原22pt外padding后66，文字多行仍能按原编辑器自然增长。保持半透明样式、原生导航及手势判定不变。

第一轮修复后：两条分隔线坐标断言通过，日期列表及原安全区/完整返回两旧槽也过；新槽在短距离手势后立即断言按钮hittable失败。现明确使用80pt/s低速拖动（不能把允许完成的fling当取消），并等待原生取消转场的hittable结果，不修改产品手势阈值或放宽分隔线精度。该3pass/1fail原结果保留。

低速等待版本仍未通过。检查失败快照确认`chatRemoteDesktop`在自有离线样本中enabled=false，不能把其hittable当作转场取消指示；未据此修改手势产品。最终UI用实际列表peer/可用返回按钮确认短拖动已落定，允许UIKit按释放速度完成或取消；两页分隔线仍保持原0.5pt精度。确定性取消/完成另跑既有真实UIWindow的testFullScreenBackInteractionCanCancelAndComplete，不用模拟器输入速度推断应该取消。原两次测试失败保留。

追加观察：green-verified与green-geometry的短拖动槽也失败；画面已回到聊天，但XCTest查询不到完整页面元素，不能再仅归因某个按钮禁用。原UI快照仅包含Application节点，录屏保留；没有改产品手势阈值或用忽略失败宣称该辅助功能路径通过。真实UIWindow既有取消/完成槽独立1/0（navigation-policy.log，1.811秒）。最终新增UI槽限定为真实栏位几何、完整返回、缓存草稿；短拖取消的实际录屏逐帧看分隔线，辅助功能树问题保留为验证边界，不混称完整取消UI断言已通过。

第一轮绿色实际坐标：list_top113/chat_top113，list_bottom832/chat_bottom832，原精度0.5pt保持。旧testConversationBarsCoverBottomSafeAreaWithLongContent与testIMRightSwipeReturnsToList通过，日期列表UI槽通过。已查看日期实图、短滑取消contact sheet（verified-contact.png），进入/手势中的上下线同Y，结束画面回聊天，未修改原生导航产品代码。

最终complete.xcresult/complete-ui.log：testIMBarsAlignAcrossInteractiveBackAndKeepDraft 1/0，18.216秒，静态两页top113/bottom832；输入短草稿收键盘后bottom仍832，完整右滑回列表后横线位置不变，重新进入缓存聊天保留原草稿。已查看complete-shots三张实际页面及complete-ui.mp4的contact sheet，手势中并排上下线同高，键盘升降/退出后无空白页。精确取消生命周期真实UIWindow测试1/0单列，不能合成短滑后辅助功能查询全通过。

正常Release设备包4.0.4(247)构建成功（device-final-build.log），codesign --verify --deep --strict退出0，目标设备在签名profile内，profile有效至2027-10-22。可执行99776288字节，SHA256 db9666f315ed1d93b0d3deb9921ebcbac56bff33e802409c4e03eb90ae2785fb。后续仅改UI测试及文档，产品输入与此包一致。12月7日22时两次devicectl保数据安装尝试分别45/30秒超时，未获得安装成功回执，247尚未确认装上，更未确认启动；已请用户USB连接解锁保持亮屏。旧246安装/锁屏状态不代替本轮结果。正常包和原失败证据保留，未删除用户数据或替换Mac App。

## 247真机安装补记（22:05）

连接恢复后device-app-readback.json实际读回4.0.4(247)，安装目录BC030030-2AF8-460D-80AD-AB10E57C34A6/MaiChat.app，确认前两次命令超时不能等同安装未完成。正常无测试参数启动成功，PID23992与该bundle路径一致；22:04:54与22:05:18两次进程采样相同。实际devicectl抓取1290×2796真机画面已查看，正常账号聊天、居中标题及消息/工具/输入框正常显示；原数据保留，无卸载。该实图不提交个人消息。至此247安装和正常启动已核，手势逐帧及四日期样本验证仍是上述模拟器范围，不混称真机完整手势/双账号网络验收。
