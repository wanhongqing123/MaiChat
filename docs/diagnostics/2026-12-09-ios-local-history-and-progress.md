# iOS 本地历史打开与进度一致性

2026-12-09，用户在已更新的iPhone给出10秒视频，指出末段点开IM会话延迟；另要求
Creator不闪“已送达”，截图表明typed重连进度与“正在思考”同时可见。

## 现场与确定链

只分析用户提供的视频，原件未修改。末8秒原始取帧/metadata存于
.cache/ios-main-tab-performance-20261209。最后动作是从IM会话列表进入私聊，不能
混为Creator主tab切换。视频不显示触摸位置，未仅凭静止帧推断真实tap时刻或CPU栈。

ChatView等loadInitialMessages返回才设置preparedContactID。旧实现本地首屏/Markdown
已准备、hasLoadedInitialPage已提交后，仍await SDK toolHistory；最多五页。已有本地页
再进入也await同一补拉。用户进一步明确历史应只读应用DB，不需打开时访问IM服务器。
因此修复不只是后台化补拉，而是删除普通IM读页的隐式SDK历史请求。

## 改动

- 私聊首次/再进/翻页/重连不再扫SDK工具历史，删除对应扫描状态/游标。
- 群首屏、本地页耗尽、群摘要刷新及host只读历史也去掉groupHistory补拉与SDK游标；
  好友/群成员资料刷新、实时入站持久化、发送ACK/清理写、账号/clear epoch保持。
- 历史的工具记录已在receiveToolFrame→同一持久化actor.ingestToolFrame事务保存，
  成功后才upsert卡片并返回persisted；本轮不删这条接收/写链，也不伪造ACK。
- 账号reset同时清本地focusedToolRuns；不再依赖旧SDK扫描顺便清这个显示窗口。
- accepted outbox仍由原队列/持久回执维护，只在显示层隐藏成功状态，unknown/failed/
  retry入口保留。正文仍沿共同消息行，不变更消息/请求ID。
- 当前真实turn的typed modelRetry控制思考占位隐藏（保布局/关闭点击及a11y），重连
  overlay是唯一进度。结束恢复思考，不向消息或模型上下文添加状态；不猜英文错误。

## 本端回归

自有SDK边界可一直挂起，真实RootView/本地首屏正常入口，原代码标题1秒硬控RED；
并非更改产品读取来制造失败。修后相同入口标题/本地最后消息出现，SDK history reads=0。
首轮三项+SQLite分页4/0；扩到群阅读/append/返回锚点，最终5/0（52.1s）。成功状态隐藏
仍强制检查待确认/失败与两重试按钮；重连强制检查思考不可见且清状态后恢复。无跳过。
截图、原RED和后续原始日志/xcresult保持，未代称实际用户所有网络/历史场景已复现。

现有本地工具Store正式用例补验提交后才返回卡片、原ID/输出/终态序号跨重开保持；
两项正式用例本端实际2/0（0.064s），回执另存tool-local-store.xcresult/log，不借源码检查冒称执行。

## 交付边界

源码提交后正常签名构建254，核对完整manifest/同bundle与团队，保数据更新后另记
运行回执。当前253已实际安装并无参数启动，PID29779两次新bundle读回一致；253的
主tab暂停修复已独立3/0，不借其安装回执提前称本轮254已更新。
Mac实际App、a985原件与public506未动。Windows/Android同类隐式漫游补拉由本端
平台owner分别处理；Creator跨设备来源协议与IM SDK历史拉取不混删。

当前桥的active只标记该session最新in-progress消息；后续assistant分段ID不保证等于
初始turnID。因此思考隐藏以已在model验证过session/turn的typed retry + 当前active
标记为准，不按ID相邻位置猜测、不改桥协议。自有fixture刻意使用不同的消息ID/turnID，
补跑同一互斥控制实际1/0，另记retry-segment-green.xcresult。

状态实际截图补验2/0，已查看成功正文无已送达尾巴、unknown/failed保留提示及重试，
重连页只出现typed重连提示、当前思考及时间不叠显。截图/日志存status-visual-green。
已安装的253独立回执：普通无参数PID29779，两次同一新bundle读回；本轮254另验。
