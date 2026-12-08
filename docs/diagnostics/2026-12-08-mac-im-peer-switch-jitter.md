# macOS 普通 IM 好友切换：分批布局引起右侧消息抖动

2026-12-08；Mac Cocoa 本端。用户 18.83 秒录屏 `144115250159782623-1796710800-2456982455.mov`，3024×1964、30fps。只读核对用户正在运行 `/Applications/MaiChat.app` 5.0.6，PID 50763；不停止或替换该 App。本轮源码基线 `fae2f2058`，修复与本记录同次提交。

## 复现和预期

普通 IM 在两个各有长消息历史的好友间来回点击。右侧应直接显示新会话尾部，后续分批补入更早行不能把已显示消息上下推移，也不能把旧会话回调应用到新会话。用户主动往上阅读后，新消息不应强拉到底部。

录屏 6 秒附近逐帧观察：选中新好友后右侧连续移位，伴随旧像素残影；并非左侧选中项本身反复改变。既有 5.0.6 的 `scrollMessagesToBottom` 在第一次 rangeChanged 后断开，而 6 行首屏之后还会补多批消息。该代码在 5.0.6 源码 `bc6519ad2` 与本轮基线均存在，不归因于今天新增的手势预取。

## 原生失败证据

新增 `MainWindowLayoutTest::peerSwitchKeepsTheLatestMessageStableDuringDeferredHistoryFill`，自有两好友各 80 条不同长度中文消息。逐次实际 viewport/container Paint 采样最后一条正文的底边，不只断言最终 scrollbar 值。

修前同一好友的底边依次 -1263、340、609、880、1029、1218、1219px，跨绘制移动 2482px，测试红。`.cache/im-peer-switch-jitter-20261208/red.log` 保留。后续拆分验证发现，仅将底部跟随改成持续范围监听仍不够：初次绘制还会取得新行默认宽度与旧 container 高度。中间阶段 2446/538/117px 失败均保留，不计为验收通过。

## 修改

- 重建与 prepend 在同一原生控件容器中提交布局：暂缓该 scroll area 的中间绘制，显式交付新行首次真实 resize，激活嵌套布局，按 viewport 宽度与布局 totalHeightForWidth 更新 container 和滚动范围，再恢复原生绘制。只派送本子树 LayoutRequest，不泵用户输入、SDK 回调或计时器；布局收敛有 8 次上限。
- 尾部跟随覆盖多次范围变化，不在第一次范围变化就断开；程序/用户明确离开底部后停止，读旧消息仍用原可见锚点。新发送/回到最新优先取消历史预取。
- rebuild 采用独立代际，A→B→A 的旧 A 延迟批次不能通过仅比较 peer 的检查。分批回调的递归 shared_ptr 改为弱引用回链、由实际排队任务持有，结束/取消后释放。
- 首屏仍同步 6 行，其余仍分批；没有增大同步窗口，没有切换到第二套消息数据或核心进程。

## 结果和可视验收

复用 `.cache/remote-tool-cards-20261202/build`，普通 OFF/OFF 构建；最终正常 maichat 与测试构建成功。

- `final.log`：当时所选 8 个函数 + init/cleanup 10/0，含几何、真实列表点击、历史预取两槽、活动状态切会话/追加、编辑区缩放和显示前恢复长消息。
- 几何槽后补观察 container（Qt 可合并 viewport 的清背景 Paint），不放宽 2px 几何断言；增补快速 A→B→A、历史阅读中新消息到达。`native-green-r3.log` 最终 3/0；三次切换各次 Paint 底边均为 609px，移动 0px。
- `ordinaryImSwitchMeasuresItsOwnRenderingPath` 实际 QListWidget 鼠标点击 5 好友 × 2 轮通过并保草稿；暖切点击约 3.6–4.2ms、首绘约 11–14ms。首个字体冷启动绘制 118ms，未把它隐去。
- `native-frames-r3/` 为 QScreen 实际屏幕像素，不是 window.grab 强制重绘。已查看各次切换的实际帧；无原来的文字残影和连续上下移位。r1/r2 仅观察 viewport 时部分切换无清背景 Paint，属于测试观察点不足，原日志保留。
- 历史预取阅读锚点仍为 439→439px，切会话不串内容。新消息到达时读旧位置保持，消息实际增加到 81 条后断言。

本轮尚未替换用户 `/Applications/MaiChat.app`，Windows 尚待同源 Cocoa 之外的本端回执，不把本机结果写成已安装新版本或 Windows 已通过。视频缩略图、附件时间位置、iOS 历史转圈/按钮样式为用户随后新增事项，另行处理。
