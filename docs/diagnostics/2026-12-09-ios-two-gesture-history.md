# iOS 历史预加载的两次手势与像素锚点

2026-12-09。用户明确：当前顶端消息A，第一次向旧历史拖动只准备本地页，A不移动；
这次手势结束后，下一次独立拖动才能浏览已准备的页。按同一规则覆盖私聊/群聊/Creator。

## 实现

复用原MessageScrollPositionReader与同一个UIScrollView pan/KVO观察，不加另一个
历史引擎或数据库。UI行以真实稳定展示ID登记弱UIView几何；只在准备时捕获当前可见
行的viewport像素，不用整页first ID的scrollTo(top)，也不把append高度误当prepend。
工具组标题用成员ID别名跨页复用，业务/SDK ID不伪造，标记不进入消息/模型上下文。

第一手势从已加载顶部向旧页拖动时消费该手势；保存最后idle像素以去除pan回调前的
少量bounce。新页及布局完成后仍保A，下一次独立pan才解除位置保护并浏览，不在该
浏览手势中连锁取下一页。数据在松手后到达也保持A。scope/账号/页面变化丢弃旧恢复，
geometry/cancel回调带attachment身份，旧Coordinator不能撤销新绑定。

私聊、群聊、Creator统一接同一reader/行标记，删除旧的首ID→top强制跳转。明确
“回到最新”/搜索/发送定位会同步撤销旧hold，不能被位置保护拉回。Creator旧房间的
加载完成不能清掉新房间的loading token。布局不逐像素发布SwiftUI State。

另修原有群缓存边界：本地已读尽40，重进只显示20时，hasEarlier同时核cache>visible，
先开放已在内存的下一页，再读本地DB；不恢复SDK fallback。

## 复现与回归

自有真实SQLite60条，普通reader与原生手势：首屏20，定位A040，第一次真实pan后
继续按住2s；实际SQL页已变40，在手指仍按住时及松手后A均<=1pt。下一独立pan能
浏览新页且总数仍40。另2s延迟页在松手后返回，A同样<=1pt。

- 首候选held样本3pt失败（91 vs88），源是UIScrollView在pan target前已应用bounce；
  改捕最后idle几何，原1pt断言未松，后续通过。
- 原群回到最新先被hold拉回，明确跳转同步cancel后原append/返回/锚点槽通过。
- 群40本地DB控制包括metadata正常持久化，selectGroup真实公开路径重进20，再本地
  cache展开40，最旧0可达。早先fixture遗漏metadata，正常启动恢复空群使cache-count0；
  独立账户与持久化metadata后控制1/0，未为测试更改产品恢复行为。
- two-pan-final.xcresult 五项5/0（60.6s）：held/晚返回/群40再进/原群阅读与回最新/原SQL分页。
- 后续attachment token+Creator request token同源复验：held/晚返回/群阅读/群40各过；
  原Creator fling夹具曾误选不可见侧栏。只改准确的ai-message-timeline，原顶部0/底部79
  内容边界保留，creator-paging-focus实际1/0（90.2s）。不把首次夹具错误称产品失败。

缓存 .cache/ios-main-tab-performance-20261209/prepend-*、two-pan-final、group-cache-*、
creator-paging-focus 保全部原失败与回执；这些是分别运行，不冒称一次全量6/0。
## 255 真机安装回执

产品源19266a2cb847f003a5903ec54af2524187de0009，正常合并8f82a0e6b；
随后bd281仅Android/诊断变化，iOS产品树保持精等。Release正常构建退出0，
105文件清单、deep/strict签名、原团队及目标设备许可均通过。
EXE SHA256 `f4350847987003f81b069c601e059ec77e72fdcbe3962c436d28588ae73933fa`。

2026-12-09 18:11 +08:00，已连接iPhone14ProMax/iOS27.2保数据覆盖安装完成，
实际读回com.kongshang.maichat、4.0.4/255；普通启动无测试参数。
新bundle `CAD6659B-098B-440A-9CCE-6C8DB6F1D3FB/MaiChat.app`，
PID30275两次独立读取均与该bundle executable精等。未卸载、清数据或读取账号、
聊天及剪贴板。此为255自身安装与运行身份，不借254的PID30212。

冻结输入/签名清单在缓存device255-19266/manifest.json；安装、正常启动、
app元数据、两次进程原始JSON及device255-installed-receipt.json同目录保留。
已实际查看two-pan-final与Creator原生fling截图。触摸/像素断言来自自有模拟器
原生界面；真机本轮只核安装及正常进程，不冒称在用户聊天中自动执行过手势。
独立只读审未见新增确认P1/P2，审查本身未代跑Swift或设备。

255冻结输入用于安装追溯，254/253输入为本任务回退依据；保留原失败和回执。
Mac旧构建缓存当前已不存在，本轮未重建完Mac同源产物，不以旧包替代该验证。
没有真实模型/用户数据库操作，Mac实际App/public506/a985未改。
