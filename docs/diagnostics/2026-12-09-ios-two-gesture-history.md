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
签名255构建/安装待源码提交后另核，不借已装254回执说255已更新。
没有真实模型/用户数据库操作，Mac实际App/public506/a985未改。
