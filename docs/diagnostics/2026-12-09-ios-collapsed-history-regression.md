# iOS 255 私聊折叠工具组阻塞历史浏览

2026-12-09，用户在真实255普通IM私聊连续下拉仍无法浏览更早记录，并明确顶部为折叠工具消息。
255实际安装身份与此前回执不改；该使用场景未验收，先前独立reader和纯文字用例不能覆盖它。

## 复现与证据

实际ChatView/MessageListView、AppState、本地SQLite分页，2544条自有记录；首20条包含
同一run的7条工具和13条正文，第二页20条继续并入该run。成功提交到正式account scope后，
首下拉真实SQL变40、摘要Shell27次；再连续3个原生pan仍40，期望读取60失败。
collapsed-private-account-red.xcresult实际1失败/16.32s，截图已查看。
早先夹具canonical scope不匹配被正常DB校验拒绝，0条前置失败单列保留；修夹具用正式
LocalChatHistoryStore.toolScopeKey后才取得上述业务RED，未改DB校验/存储规则。

首候选只放宽Y差与浏览手势门禁仍失败，collapsed-private-green四项3过1失败。
只在DEBUG simulator显式env启用标量日志，证实新head且loading=false时旧anchor为missing-key、
resolvedY=nil，后续pan ready始终false。collapsed-private-entry-trace原失败及日志保留。

## 修复

同一消息key允许登记不同UIView的弱引用，移除只针对该view；SwiftUI先建立新折叠组、
再更新/销毁旧组时，旧组不能覆盖再擦除新组已登记的共同成员。读取选择仍在当前scroll/
window且已排版的最新登记，旧页面/attachment取消边界保持，不强持有旧视图。

同run补页可完全不增高；准备完成不再要求锚点Y必须变化。下一浏览手势已标记为消费
准备页时，不得再进入近顶预锁分支。仍不由此自动多读下一页或恢复SDK历史访问。
源、存储、协议、Core C++与其它平台不变。诊断只在自有模拟器env开启，Release不含该探针。

原真实折叠私聊同用例修后1/0（17.97s），实际工具组之前的2503正文可见；不仅验证count60。
随后加强为明确两次手势一组，并补新增高度仍在240pt预取区内的短页；原held<=1pt、晚返回、
真实普通私聊、群回最新和群40再进一起回归，原同轮collapsed-final-native为6过1失败（短页前置手势多消耗一次），不是全绿。
该夹具先前在count轮询间用快速fling，SQL返回可能恰好跨入下一pan，使测试先消耗了浏览手势；
固定为第一次完整原生pan一直按住至SQL完成，原位移>30pt/最终count60/实际2503正文可见
断言未松。collapsed-short-final实际2/0（37.49s）：普通折叠跨页与新增高度152pt短页都通过，
浏览手势count仍60、不连锁加载。其余五项按住<=1pt/晚返回/实际纯文字/群阅读回最新/
群40再进来自同产品上一轮各通过；不把两次结果冒称一次全量7/0。
已查看业务RED和registry-green实际旧正文截图，保留原失败/trace与源输入。

## 交付边界

正常Release源1ac7e6c5fd1ffd2812c345c1e7cc03085b21fe1e构建退出0，
105文件清单与deep/strict签名、同团队/原目标许可校验通过。
EXE SHA256 `4021a83f714e5adcd4bc94e9e89975937f1e074058261c6278f038a4ada0e05b`。

2026-12-09 18:40 +08:00，已连接iPhone14ProMax/iOS27.2真实保数据覆盖安装完成，
读回com.kongshang.maichat、4.0.4/256；普通启动无测试参数。
新bundle `8C39DD95-D332-45AF-B7EB-E997F6311DF0/MaiChat.app`，PID30406两次独立读取
与安装路径精等。未卸载/清数据，未读账号聊天/剪贴板。安装与正常运行身份为256自身回执，
不借255/PID30275。真实手势回归使用隔离模拟器实际私聊与自有SQLite；没有自动操作用户
的真实会话来宣称该会话已恢复。

独立只读窄审未确认新增P1/P2；审查未运行Swift/设备。新增152pt短页的原生测量与成功
回执保留，测试尚未直接assert新增高度<240，作为夹具前置的后续加强项单列。
project.yml旧build255说明随后只改注释，不改变冻结源/产物。
原始install/launch/apps/processes-first/processes-second JSON与
`device256-installed-receipt.json`、device256-1ac7e6c/manifest.json同缓存保存。缓存统一在
.cache/ios-main-tab-performance-20261209/collapsed-*，保原失败、trace、截图与录像。
不读取用户聊天、账号或剪贴板，不请求真实模型，不操作用户Mac桌面/运行App，不改公开506。
