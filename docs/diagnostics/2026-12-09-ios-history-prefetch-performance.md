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

## 257中间安装与258连续手势收口

257源e9b2已正常Release构建/105文件/strict签名校验，2026-12-09实际保数据安装成功；
EXE87314066b1cbe0665e5d49e1090e67b8129f2fddfb1c9a9f7cc5f1612f7c0bff。
后续被动读到新D1602FEB…bundle进程PID30534；本任务未在该安装后主动launch。
安装发生在独立连续手势复核返回前，记录为中间态acceptance=false，不能倒改为未装或已验收。

独立审指出pending预读在松手后才抵顶部、同一次手势反向到最新的两条分支；先取原生控制：
- CADisplayLink只读实际scroll偏移，确定finger已在正offset释放且真实decelerating；实际draw最小
  -2.333pt低于-1，业务RED。原探针错误同时要求!isDragging排除了惯性，原计数证明本runtime
  dragging115/decelerating108有重叠；改用isDecelerating&&!isTracking，不改系统状态、不放松1pt。
- XCTest坐标公开drag不支持多段；只在UITest target沿本机已核Apple runtime eventPath/daemon
  合成同一条60Hz实际touch路径，不在产品加私有API。稀疏端点、Any/AnyObject编译和带时间戳label
  等前置问题保留，不当产品RED。初次same-pan控制被初始回底bottom-clear遮蔽；等待真实
  navigationArrival ready后，同一次反向+普通receive真实incoming使readingMode=history≠latest，真RED。
  查可用区域用composer上沿，未以包含safe-area的宽AX scroll frame掩盖被遮挡文字。

修正只在同一reader：pending真实边界保护移入统一offset观察，覆盖手指离开后惯性；非固定预读
允许向最新反向恢复near-bottom/ordinary follow。near-bottom必须保住正在向旧方向移动的意图，
否则消息count变化会错误执行自动回底。另记录初始导航回底不能覆盖当前账号已发生的用户pan，
用同一MessageScrollIntent的非发布交互标记，不重建body或冒充SDK ID。

定点continuous-pan-green两项2/0；完整continuous-final-native及build258-native各11/1的短页失败
均保留，日志bottom-clear明确了计数变化/初始回底干扰，未改原>30pt/count60硬控。
最终build258-intent-final同一轮12/0（132.337s），涵盖全部前10与两条真实连续手势。
正在做258签名/安装，实际设备身份另记；不借257/256。

## Mac 5.0.7下载追加

Mac e9实际构建与发布8a的六个产品树及全部非iOS/nonDocs输入差异为0，仍保真实e9来源，
不称整个repo相同。348文件/26MachO/min14.4/strict/10后台目标及DMG镜像校验见独立记录。
发布下载与操作用户电脑分别处理；旧Mac进程/程序始终未停、未改。

Mac三件新名追加475170734/v5.0.7：首次gh大件unexpectedEOF，metadata两件已成功；随后观察
自建失败starter855598515。不并发新POST，按协作者授权只中继原件：整件IM未送达后，改13片
20,000,000B上限、2在途，全部ACK+逐片SHA后Root合并整件791346fe…精等，清唯一失败starter再传。
最终DMG855701563 uploaded/241071687B/SHA791346fe…；metadata855596537/78139/SHA22f13293…，
SUMS855596539/199/SHA39ea98fc…。本端独立API读回3件state/size/digest与原7件不变；Root匿名
HEAD/GET200精等。原件无重包/重签，Mac GUI/smoke/install未验收、adhoc未公证写入manifest。
13片共241071687B自有副本已在完整ACK和合并后清理，原DMG/小证据保留；无后续重传/覆盖/tag动作。


最终短页收口还明确区分了两条迟到回底：navigationArrival默认定位需让位于当前账号已发生的pan；
messages.count的默认回底也不能把刚发起的历史预读当作普通latest更新。因此发起历史预读仍记录
真实阅读意图，在toward-older的跟踪/惯性期间保留它，仅反向/停止后恢复latest。单纯因仍在60pt
容差内就过早恢复latest的候选再次造成短页11/1，原失败完整保留。最终12/0保>30pt/count60和1pt。
新交互标记只作UI初始定位失效，不是权限/SDK身份；既有actions account/turn/page generation不变。

正式Mac10asset已由本端独立GET读回：新增3件均uploaded且size/digest精等，原7件id/name/state/
size/digest全等。DMG匿名下载与metadata匿名GET由Root另验200；此后停止全部中继/POST。
Mac原App及GUI/安装限制保持；旧37release/42tag保护验证归发布统筹，不冒称本端重跑全量。

## 258实际设备交付

3481c956e冻结正常Release4.0.4/258（EXE SHA786d98003c8e2729525a507df0bf53eff4969569983963eba944d9918e384c26）通过localNetwork保数据覆盖。首次180s超时/exit2保留；重试600s安装success/exit0。普通无参数launch success/exit0，PID30903；安装元信息读回258，新bundle078ECA12-35F9-42D3-B681-882E9C0C329A，两次间隔3s进程读回均30903且同bundle。不借257身份，不卸载/清数据，不读真实账号、消息、剪贴板。软件验收为前述自有模拟器12/0和视觉2/0；实际手机只验安装/普通启动身份，不冒称重跑用户真实会话。原始JSON和device258-installed-receipt.json存taskcache。

Mac当前用户自行安装/启动5.0.7、PID48301、EXE c8db9f78eaacecb1dccd753a94831289cc47b7c62d89d9c7271540482f103e40，与发布原件一致。此前14910仅历史；本任务未操作用户窗口或安装/重启Mac。新现场进入IM页底部空白/短句时间换行/图片配文时间远离另立窄布局复现，不以旧iOS结果代报通过。
