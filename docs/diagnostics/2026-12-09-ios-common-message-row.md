# iOS 共用消息行迁移（验收进行中）

2026-12-09，Mac arm64；正式源码基线 d0efc7dfa（桌面产品 a8ef）。
用户要求 IM 与创作中心共用消息行、菜单、工具和媒体展示，删除旧的引用/用时/复制 footer。

## 操作与预期

从普通 IM 或创作中心进入已有消息页：正文、引用片段、工具、图片/视频/音频/文件
使用同一消息行；长按进入原 IM 操作浮层，选择、复制和联系人转发沿普通入口。
工具组只展开用户选择的详情；远端字段继续使用真实后端 revision/cursor/字节预算。
附件 pending→ready 或失败→重试保持同一真实 source fragment；切账号/会话后旧下载、
权限决定、转发准备和联系人选择失效，A→B→A 的新动作重新可用。
音频共用唯一 NativeVoicePlayer，离开归属暂停并保留位置，返回不自动播放；用户显式
恢复仍从保留位置继续。图片保持源缩略图隐藏与当前位置返回，视频沿原真实列表预览。

## 实现范围

- Core 的 ConversationMessagePresentation 仅是普通展示值，不新增协议、事件、SDK消息
  或 approval token。消息和 part 保留源 ID；动画 UUID 只属于 UI 生命周期。
- ConversationMessageView 是 IM、Creator、待发送内容及权限卡的共同展示；工具组头、
  四字段、图片/视频/文件控件和音频后端共用。原 Creator 单独绘制路径与旧 footer 删除。
- Creator 的 AICreatorMessageProjection 在现有后台准备队列解析已收到的工具/媒体信息；
  不在 SwiftUI body 读文件、扫描整个列表或重构 Markdown 后二次解析。原文复制保留
  原 Markdown，工具字段保留原始字节/无效 UTF8/保留窗口和真正的续读入口。
- 菜单与联系人选择复用原 MessageActionDialog/ForwardMessageDialog，普通媒体准备与
  sender 执行转发；选择前后重核来源、账号和 accepted contact。没有 OS share 代替转发。
- 权限卡保留实际 per ID、付费后果/请求与真实 choices；输入同 ID 变化会使旧展示和
  旧完成失效，不用 partID 或虚构 SDK token 授权。
- 不修改 shared C/md4c、移动 C++桥、Android/JNI 或桌面并行写入范围。

## 已运行与未完成

Foundation 原完整块语法 18/0。新增普通展示值测试 5/0：大量 Unicode/CRLF 原文分片
完整重组、长行不截断、真实字段源字节与显示页分离、同 ID 权限内容变化、选择内容
与原文互不覆盖。它们没有代替 SwiftUI/播放/手势验收。
正常 Simulator App、UI test bundle build-for-testing、Core test bundle，以及 unsigned
设备 Release 均已构建成功；后续界面窄修还须更新最终设备构建身份。

实际 GUI 仅在任务专用 iOS 26.5 Simulator 1EA77B30-FA07-434E-B4D8-7ED6FFF6CF2A
运行，使用原有隔离 fixture，不触真实模型/用户桌面或正在运行的 Mac App。
首轮在进入页面前 CODESIGNING Invalid Page；CODE_SIGNING_ALLOWED=NO 留下的嵌套签名
经逐项 verify 确认无效，任务产物逐项 ad-hoc 重签后 deep/strict=0。原 crash/log 保留。
第二轮真正进入页面，两个用例共 9 个断言失败：日期并入正文造成旧精确标签不匹配，
纯空白完成片段遗漏说明，以及共用行的图片可访问控件未找到。截图可见真实图片及
前后正文，但该轮未执行成功的像素/顺序断言，不能称已通过。
第三轮空回复用例（四形态）实际通过；图片的真实像素与前半位置检查已过，唯一剩余
失败是末段正文现在附带 IM 行内时间，旧的完整标签无法匹配。只调整该源标签的
BEGINSWITH 定位，继续保留真实图像像素、首尾位置和一次下载断言。完整结果待补。
共用行显式保留 accessibility children，原 IM UIButton 可供两源使用，不把图片变成
只有行操作的不可达控件。新菜单/选择用例不写共享剪贴板、不触真实发送。

缓存：.cache/ios-shared-presentation-20261209/ 的 row-*.log、native/、签名回执及
row-source-inputs.json。未完成结果 bundle 也保留；测试结束后 driver 未正常退出的
记录与 suite 原始失败日志不改写。
尚待完整原生菜单/选区/代码横滚/历史锚点、连续媒体、横竖屏和真机回归；未安装用户
iPhone，未停止/替换用户 Mac MaiChat。a985 原件及 public 506 未改。

## Mac 同源消费

桌面正式 a8ef 在本 Mac OFF/OFF 正常构建成功；纯 offscreen Qt、不显示 Cocoa 窗口：
App78/0、DB41/0、Group16/0；凭据首次获取/失败不重放/取消三控制加 init/cleanup5/0。
这与 Windows 实测独立。344 文件私有 App 已在新任务目录封装，26 Mach-O 依赖闭包无
缺项且 deep/strict 签名=0，没有执行 Mac GUI/smoke、安装或重启。
缓存 .cache/mac-credential-path-20261209/mac-a8ef-receipt.json 与
mac-package-a8ef-manifest.json。新包不改变旧 a985 私有原件或公开资产。

## 真机连接

用户随后明确报告 iOS 已连接。只读 devicectl apps 查询成功，指定同 bundle 的实际
版本为4.0.4/build251；没有读取聊天/账号内容，也没有因此提前安装候选。真机更新
继续在当前界面回归和产物签名校验之后进行，保留应用数据。

## 最终源码验收与失败轨迹

原生独立用例合计12项分别实际通过：空回复四形态、空回复边界、共用菜单/选区、
图片像素/顺序/单次下载、同临时对象失败重试、真实Core工具字段续读/restart/状态恢复、
CJK强标签、表格、实际SQLite上滚分页、会话横向手势、共享原生音频、代码横滚。
这些是分组执行的结果，不冒称同一轮12/0，更不代替实际账号的全部流程。
已查看空回复、共用菜单、真实图片、音频状态和代码横滚截图；复制按钮横向位置保持，
横滚正文有实际位移；音频为自有静音WAV，使用正式共享NativeVoicePlayer/AVAudioPlayer，
验证暂停保位置、warm说明更新不暂停、A→B→A不自动恢复以及显式恢复后的时间推进。
不触付费请求/用户剪贴板或桌面。

工具首轮skip缺记录，随后旧版SQLite虽有消息但产品current工厂按设计打开新库，故真实
NotFound。只把Debug/simulator夹具收口到当前格式v2：现有Core Store产生真实索引和
权威JSONL，128文件/单文件4MiB/总16MiB与逐文件SHA限制；原产品存储门禁未改。
同一个工具槽最终1/0（21.8s）；原参数、原输出、错误、真实续页、restart和恢复断言未松。

音频/代码首次test-without-building选中0项，不记通过。正常Xcode test需要显式沿用
项目iOS16最低版本参数（Pods旧默认值会被新SDK拒绝）；补该构建前提并正常签署App和
测试Runner后，实际2项执行0失败（23.8s）。保留0执行与构建失败原件，不倒填首轮。
当前receipt在row-audio-code-official16-ui.xcresult；其余各组row-*.xcresult/log保留。

源码提交后重新构建最终签名版、核安装输入，再保数据更新指定已连接iPhone；安装
回执将另记。此处不提前称252已安装。Mac实际运行App/a985和公开506仍未变。
