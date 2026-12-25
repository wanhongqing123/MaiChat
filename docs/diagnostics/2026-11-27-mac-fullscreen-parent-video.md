# Mac主窗口原生全屏后首开播放器

用户2026-11-27给出明确稳定条件：MaiChat主窗口处于macOS原生全屏时，从创作中心或网盘打开播放器近乎铺满屏幕；主窗口非全屏时正常。预期主窗口仍保持原生全屏，视频是同一Space中独立的等比2/3窗口，不能被自动带入全屏，也不能退到其它Space隐藏。

基线main be971+已交付R3工作区；R3归档与用户当前进程不替换，不使用已交给用户的测试账号。此前测试只等Qt WindowFullScreen标志，未等AppKit DidEnter/活动Space，原PASS只代表Qt目标几何，不能覆盖此现场。本轮先补原生完成通知前提/独立负例，再复现同一实际播放器链路；未证实前不定根因。


## 磁盘中断与回收

本轮后继fixture编译/截图期间用户报告磁盘又满，立即停止排程构建/打包，未停止用户程序。只读看到最低可用372MiB；系统swap使用22662.5MiB，VM卷23GiB，CoreSimulator目录75GiB。未将这些全部归因于本任务，也未擅自清模拟器或交换文件。

限定回收本任务已完成验包的9个staging/实际ZIP解压App及退出的私有QA App，du合计3679469568B。保留三原始ZIP逐SHA精等、所有源码/WIP/SDK/正常build、日志/清单、桌面R3及Applications。实际回收3333779456B（约3.1GiB），可用从835764224B到4169543680B，随后df约4.0GiB。36个已修改源文件逐SHA保持；没有账号/数据/Keychain或现装变更。清理计划/回执disk-cleanup-plan.json与disk-cleanup-result.json。后续只做本轮必要回归，设置低空间停止闸门，验包副本完成后立即回收，避免多轮叠留。


用户随后明确要求全部删除iOS模拟器。通过simctl关闭5台Booted设备，再删除19台注册iOS设备，均exit0；复查剩余iOS设备/Booted均0，Devices目录仅8KiB。iOS系统运行时、源码、Mac程序未删除。删除动作21.27s；文件系统延迟回收后可用空间约26GiB，swap使用从22662.5MiB下降到14470.81MiB。目录du原75.16GiB不等于立即可释放物理空间，未把逻辑总量冒称物理回收量。清理安全回执ios-device-delete-result.json，本轮不重建或启动iOS模拟器。


## 根因证据与修复末态

只读用户R3日志中的窗口尺寸/状态，运行PID52103的exe SHA025de152...与已交付R3完全一致。10:36:54正常：show前/后均1008×567 NoState；10:37:15异常：show前1008×567 NoState，show返回后1512×949 WindowFullScreen；10:37:29又恢复普通1008×567。没有导出会话正文、工具参数或媒体像素。

Qt本机qwidget.cpp:3017及官方QWidget::showFullScreen文档明确：macOS应用原生全屏使用独立Space，其中新显示窗口可能自动变为全屏。R3普通播放器沿用Primary资格（native collection128），没有全屏宿主的Auxiliary策略，开窗时被系统切换状态；不是2/3尺寸计算失效。

修复限Mac窗口桥：显示前检测Qt/原生全屏父窗，普通播放器设FullScreenAuxiliary+MoveToActiveSpace（258），保持普通层级/父对象生命周期/2/3尺寸；主动全屏前撤掉互斥Auxiliary并恢复Primary，DidExit后恢复宿主Space辅助策略。主窗口保持全屏，Windows行为不变，不改SDK/协议/媒体数据。

独立旧策略对照使用R3桥代码+无效新策略调用的私有archive，normal archive不改。确切RED为Auxiliary资格缺失（2pass/1fail，counterfactual-red.log），不冒称每次都自动拉全屏。此前两次NativeDidEnter/活动Space前提失败单独保留，不算二维码或几何RED。前提补为原生DidEnter、活动Space、原生key/occlusion，并用自有进程激活帮助器，不改产品行为。

最终Mac定点7/0、18.515s；完整进程exit0/21.698s，涵盖非全屏/原生全屏主窗、2/3尺寸与居中、同Space可见、播放器主动原生全屏→退出还原、手动窗口尺寸保持、原有初始最大化/全屏还原。正常App/test build0。ScreenCaptureKit仅过滤自有测试PID42471，主窗口原生全屏背景、播放器1008×567实际呈现帧截图1512×982/234391B，文件fullscreen-parent-player-fixed.png已亲看。没有实际模型请求、没有使用已交给用户的测试账号，没有启动iOS模拟器；未冒称完整Agent对话/实际网盘双击业务链路已单独验收。修复位于两入口共用播放器的Mac窗口层。

用户要求后续删除先给清单，已遵循：后续新验包副本先保留，不自动清理，待展示准确路径后再确认。接下来R4只生成正常产品包，不包含私有QA入口，不安装/提交/发布。


## R4交付后补记（不改变冻结ZIP）

用户要求继续原任务，正常App再次build0/0.854s，核到产品exe包含新maiPrepareMacVideoWindowState符号且不含private自动登录标记。R4 stage与实际ZIP解压签名/依赖审计及两副本隔离smoke均0。47件source manifest SHA5cfbf59d88a9db522cbdd9ed3cfeed31bbf655659beafc2c15046710f56e259c；ZIP234579102B/SHA8c69cd978d5115ccb12dd538589c981450bec2f15ade85b1f42cd89c2a627c9c；exe SHA63be64f1fbd4bbaa9c1e0c3ca638d0255abb30c6c875a098ffc0a4efe2d4d162。

桌面交付路径~/Desktop/MaiChat-本地测试-20261127-R4/MaiChat-Mac-arm64-Test-R4-20261127-5cfbf59d.zip，逐SHA保持，含说明/校验值。未替换用户现装/R3、未commit/push/tag/Release，仍Apple Silicon/macOS27.2+本地预览。全屏宿主修复图已单独通过IM发送。用户接管的测试账号未再被开发者登录或撤销；iOS设备仍0。按用户新要求，R4派生App/解压副本保留，准确路径列在待确认删除清单.md，未经新确认不删除。原源码与已发包未因后续文档补记改变。


## 用户验收

2026-11-27T12:50:33+08:00，用户whq-iphone回复“刚才的测试包已经通过了”，按紧接交付的R4记录为用户侧测试通过。未额外推断逐项测试次数、完整跨端远控验收或发布授权。产品源码、R4包、现装程序不因本记录改变；临时副本继续按用户要求等待清单确认后再清理。
