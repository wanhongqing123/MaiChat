# iOS 历史滚动热点、提前预读与发送状态

2026-12-09。用户在已装256指出：滚动不够流畅，不能只到边界才读；同时要求先测性能热点。
另指出Creator瞬时“正在发送”仍未对齐普通IM。本轮唯一写Swift，不动Core C++/协议/数据库结构。

## 复现与测量

256基线仍每次20条原始消息，工具记录占条数；旧入口需向旧方向拖24pt、进入顶部240pt区间。
使用实际ChatView/AppState/本地SQLite的自有2544条历史，含跨页折叠工具组，同样12次向旧方向
和4组往返手势。所有消息/账号均自有；没有读取用户聊天/剪贴板或请求真实模型。

先尝试对物理iPhone已运行MaiChat PID30406只采Time Profiler，设备未就绪超时退出13；
没有真机CPU样本。只读lockState为passcodeRequired=false，不推断是锁屏或网络根因。
宿主模式附加模拟器PID先失败21；改明确Simulator ID后35.64s Time Profiler真实成功。
一张未知输入表警告保留，time-profile确有CPU样本，不以退出0代替检查样本。

基线分段wall time：20条read17–58ms（第二轮最高60）、Markdown1–18ms、主线程merge/publish约1ms。
数据库/Markdown沿原actor后台执行；wall time包含排队，不能当SQL纯CPU耗时。
CPU热路径是ScrollViewCommitMutation.apply→GraphHost.flushTransactions/AttributeGraph，
及_UIHostingView.layoutSubviews，不是主线程SQL。程序内scroll coordinator自身约128ms采样包含量，
远小于图谱更新总量；不能把框架总CPU直接称某一行代码的完整根因。

统一trace10<=t<35秒、main-running样本：基线4834ms，直接可识别的XCTest AX快照2430ms另排除；
AttributeGraph叶样本2468ms，ScrollViewCommitMutation包含889ms，layoutSubviews包含1024ms。
初版宽窗口摘要含35秒后数据，另表4933/2687，不与统一窗口混算。
Trace的308/260/256ms microhang与自动化AX路径重叠，不能当正常App用户长帧证明。
剔除直接快照栈也无法完全排除自动化异步间接成本；此为模拟器Debug定位证据，不冒称真机FPS。

## 修改

保留20条原始页/原游标/账号与来源代际。向旧方向滚动时提前1.5个当前viewport读同一页，
每个手势单飞一次，UI补页只补偿锚点的新增contentY差，继续尊重手指自己的移动；不在预读期间
每个offset事件把消息固定回旧viewport。只有到真实未准备边界才转为原固定A的保护。
新head必须有当前scroll/window内已排版marker才能判ready；原折叠组多view注册修复保留。

明确慢页控制发现抵边后1.33pt回弹被保存，原1pt断言失败；改从真实head/正常top构造边界像素，
避免数据回来后把旧bounce固定成偏移。早先固定2.5秒的控制在长慢手势完成前已返回，前置失败保留；
改显式释放的自有待返回页，保20条pending及1pt原断言，不改生产DB/计时门槛。

Creator删除整个旧status footer。queued/dispatching/forwarded/accepted只有普通共用消息气泡；
failed映射普通IM失败/重试控件，unknown/failed异常notice通过同一ConversationMessageView呈现，
保request ID/isCurrent/真实队列与receipt。未增加另一个sender或另一个renderer。
真实dispatching文案存在取RED→同场景GREEN；原fixture先enqueue queued再dispatch下一条违反FIFO，
该前置失败与修正后真实业务RED分开保留。

## 对照与验证边界

提前预读候选相同trace窗口：main-running4207ms，直接AX3337ms另排除；AttributeGraph叶2193ms，
ScrollViewCommitMutation包含784ms，layoutSubviews包含872ms，scroll coordinator112ms。
此仅单轮观察，累计开放历史从基线120变候选140，自动化成本和数据量不同；不能宣传13%真机提升。
它支持没有明显放大本场景主线程CPU的方向判断；主要交付证据仍为原生手势实际持续移动、提前读取、
迟到页像素保持与折叠历史可达，而不是只把预取阈值或页数放大。

首轮prefetch-first-native六项6/0；Creator状态一项GREEN。最终prefetch-final-native同轮10/0（117.31s），含未准备抵边、提前预读不中断手势、迟到页、
原边界保护/折叠组/短页、群阅读/群40再进、Creator正常发送无footer与异常可重试。
257签名构建/安装随后另核，不借256身份。缓存.cache/ios-history-hotspots-20261209保所有失败、
原trace/XML/聚合脚本结果/阶段日志；baseline-measurement-only.patch为按执行探针重建的复现补丁，
不是当时冻结安装包回执。正式源提交、签名与设备身份另记。

Mac正常App/桌面限制保持；5.0.7由Windows协作者统一选final tag/发布，旧506资产不变。
