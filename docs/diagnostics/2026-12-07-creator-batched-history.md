# 创作中心首屏分批装载计划与验收

用户在已确认IM首屏6条/后续6条、Creator冷页整批40条的差异后，明确要求仿照IM优化。
沿用已获授权的方向实现，不增加UI入口、第三方库、Core接口或协议，也不改历史原文。

目标操作：A→B→C→D→E→A，长中文表格/多段正文/工具会话也先显示最近少量完整消息，
后续小批补齐当前40条DB页；更早按钮继续加载。快速切走、返回、清空、实时更新时，
不串页、不重放旧快照，不破坏草稿/引用/工具状态/审批/提问或当前阅读位置。

设计与执行步骤：

1. 在既有AgentPanelSessionTest增加同步首批最多6条、event-loop后完整40条、原parts顺序、
   快切取消/缓存续载、顶部阅读锚点/贴底、清空后旧回调无效的RED；原数据/断言保留。
2. AgentChatPanel.cpp/h冷页保持DB分页游标，先投影最新6条；余下只保存消息ID并按小批
   调度。每批最多6条，在完整message之间检查时间预算，首次补载给首屏绘制留出机会。
   QWidget和Markdown排版仍在GUI线程；不把“分批”称为硬帧耗时保证。
3. pending进度随ConversationState缓存，排程代数只属于活动Runtime。session+generation
   守卫令旧回调失效；warm协调不得把未显示的34条一次同步全部补建。延迟阶段点查权威
   message，避免旧快照覆盖工具/文本/审批实时结果。pending不提前登记为已投影指纹。
4. 复用recordMessageItem及MarkdownView稳定排序，不新增一套渲染器；每批保留可见条目
   offset，原本贴底则继续贴底。更早按钮先处理未投影内容，再向DB取下一页，不能跳页。
5. 恢复运行/审批/问题状态时不强制把正在阅读的用户拉到底。缓存预算计入pending身份；
   不靠增加256MiB缓存或删除历史来掩盖首屏停顿。
6. 同一32行/128行中文压力数据比较同步返回、绘制与完整补齐；功能套件验证分页、
   生命周期、Markdown选区/宽度和正常MainWindow点击。最后正常OFF/OFF构建、部署、
   staging/ZIP裸PATH smoke，核对源/EXE/进程，查看实图并记录客户现场未验边界。

代码所有权：Root负责AgentChatPanel.cpp/h，测试代理仅写AgentPanelSessionTest.cpp；
Mac/iOS工作独立，本轮不碰普通IM活动行或MarkdownView产品代码。主线直接开发，
复用r311/src与build-msvc，暂停builtin-files/Qtbase及用户App/505资产保留。

实际RED/GREEN、性能及平台结果在取得后补记。

已取得的候选证据（尚未声称交付）：

- 初始五个数据用例实际RED，均同步40/预期6，init/cleanup通过，排除了fixture编译错误。
- 首轮定点8通过/2失败仅为整40页耗尽需额外空页probe的旧分页语义；测试保留此语义，
  不修改DB页大小或通过量断言。
- 独立审查发现延迟锚点覆盖新滚动、pending期间工作目录变化两项P2，分别取得RED，
  修复后新定点12/0。工作目录变化走同会话权威重开，保留草稿并取消旧代回调。
- 首次完整面板226通过/3失败：子任务旧页与导入历史先等待当前页分批完成后再检查；
  空缓存后台历史则有排队的实时用户事件，正文出现不等于DB页完成，不能用文字或固定
  sleep推测pending耗尽。新增正常Qt组件信号historyPageReady(sessionId)，仅通知当前
  已取页逻辑投影/协调完成，不代表全部历史、绘制完成或逐请求通知；旧代不发，尾部发射
  避免重入状态访问。信号测试先取得缺失signal的两项RED，再做完整回归。
- R3同32行中文数据初测：同步cold124.602ms、viewport重绘后129.526ms；warm72.723ms。
  原基线cold515.876ms，说明首屏同步工作已降低；完整补齐仍需后续批次，不能把它说成
  总工作消失。同期MarkdownView37/0、真实MainWindow切换3/0；最终源结果另行记录。
- 性能fixture同时记录open返回、同步viewport repaint和完整补齐。启用证据截图时完整
  补齐时间包含首屏PNG写入；open/repaint时间不含PNG，且不是GPU合成器呈现测量。

最终候选R6的实测与缺口收口：

- 后台45次请求实际存储90条，不是可从可见文本猜测的45条。原queued用户事件在切回
  页面后才交付，曾推动oldestMessage并提前结束DB分页。现将已取页游标
  historyBeforeMessage与显示锚分开；前者仅由权威DB页结果推进，warm无游标时也从
  实际页初始化，不能从live控件ID反推；已有live控件不因此重建。严格90条/两次DB
  更早分页与全部45条原文回归已过，未通过drain事件来规避迟到路径。
- 最终Windows原生面板完整229 passed、0 failed、0 skipped；MarkdownView37/0；
  真实MainWindow切换3/0。候选源字节由green-r6/freeze.json绑定；所有先前非零日志保留。
- 同32行中文数据最终同步cold127.189ms，viewport repaint到133.868ms；warm71.929ms。
  原同数据cold515.876ms，首屏同步工作约减少75%。当前40条补齐到734.597ms（证据模式
  包含首屏PNG写入），不是所有工作都消失或总工作都变快；完成后历史/控件仍完整。
- 同128行压力负控制仍只保3个非活动页/260504688估算字节，首个页面仍按256MiB预算
  被淘汰；没有偷偷增大缓存。冷开同步158.768ms、repaint163.466ms；被淘汰后重返
  212.054ms、repaint215.435ms，原重返687.316ms，同机该路径同步阻塞约减少69%。
  补齐到960.942/1057.113ms（含首屏PNG开销）；原retained=0断言继续故意失败，结果
  2通过/1失败作为压力证据保留，不混称功能套件全绿。正式32行测试未改成128。

本轮只修改AgentChatPanel.cpp/h及其测试；没有Core、传输协议、模型上下文或移动端变更。
正常Windows构建与私有包验证在冻结提交后追加；不替换用户运行App或公开505资产。

## 冻结提交与正常包验收

- 产品提交 `1d4e1addbf7a489880f0d5553fdb29e818330840` 已推main。候选完整回归仍保留
  其原始base+raw-overlay身份；final/candidate-to-commit-proof.json逐文件核对归一化
  源码与提交对象一致，不重写原结果或给旧日志换hash。128行仅为consumer临时参数，
  已恢复正式32行并消费到干净同源提交。
- 正常Release OFF/OFF maichat目标构建退出0，构建后windeployqt/运行依赖检查通过。
  EXE191289856字节，SHA-256
  `9b663ef71118c858a272b8d5330f3e4e01e7eb316e0102edd951585c073a2fbf`。
- 私有staging与实际ZIP解压各87文件、37PE，逐文件摘要精等，无缺失导入。两份裸PATH
  --smoke均退出0，实际App PID58440/58120，进程EXE/版本/已加载Qt来源核齐；
  新执行known-folder探针及实际日志路径均在自有profile，不读取正常账号/聊天。
- Windows验证ZIP262126553字节，SHA-256
  `d4695ba4b5e7430d833d0b6a6922af9717391d66cc29e5137c0efcd974e83081`。
  文件 `.cache/creator-batched-history-20261207/final/dist/MaiChat-win64-v5.0.5-20261207-1d4e1add.zip`
  保留供下一步客户按原录屏步骤复验，未发布为公开505替代物；被后续版本替代后清理。
- 已查看32行首批/整页及128行首批/回访四张真实自有窗口图，最新内容正常，补齐前后
  阅读位置一致。所有非零尝试、压力负控制及原证据保留于本轮cache。
- 再核对载荷摘要与绝对路径/非重解析点边界后，仅移除本任务staging/from-zip副本
  870132102字节；保留最终ZIP、活动build、原日志和小证据。

本记录完整平台验收范围为Windows；Mac按同一提交独立复验，结果以其真实回执为准。
客户录屏那台机器未在此安装或测量，不把上述数字当现场数据。已运行App、用户数据、
公开5.0.5、iOS/Android和暂停Skill/Qt补丁均未替换或改写。
本轮仍以完整message为原子单位，单条巨表及endBatch布局不可抢占；8ms是消息之间的
解析收口预算，不是每帧硬上限。Warm权威查询仍会同步执行，未声称全部性能问题归零。
