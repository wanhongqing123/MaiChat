# iOS 4d 共用消息行的独立只读审查

审查日期：2026-12-09，Windows 本端；正式对象 `4d1501a05`，父提交 d0efc7df。
合并 main 2940dd3e 后 `git diff 4d..2940 -- MaiChat/ios` 为空，Swift 产品树精等。
仅读取提交对象和调用链，没有修改 Swift、构建 iOS、操作模拟器或真机。

## 范围与结论

18 文件只涉及 Swift、pbxproj、测试与诊断，没有 C++、shared C、桥、JNI、Android 或
Qt 产品变化。已核 IM 与 Creator 共同消费 `ConversationMessageView`，原 Creator
正文/footer 绘制被移除；普通展示值保留真实消息/part/per ID，不以 UI UUID 伪造 SDK
或 Core 身份。菜单共用原 IM host，转发准备与联系人选择前后有 owner/account 校验。
同 ID permission 使用完整值比较拒旧闭包，媒体仍走源下载能力，单一原生语音后端。

未确认该提交新增的 P1/P2；这是静态审查结论，不是独立运行验证或全部流程无风险承诺。
Mac 报告的 Foundation 18+5 和独立 GUI 用例回执不转记为 Windows 执行。

Debug fixture 导入函数明确位于 `#if DEBUG && targetEnvironment(simulator)`，只认
owned 临时目录、v2 marker、128 文件/单文件4MiB/总16MiB及逐文件 SHA；没有回退
正常 Core 的旧库迁移门禁。AppUITestSupport 外层 DEBUG，普通测试入口另受 simulator
条件约束。pbx 修改增加 sources，没有放开 Release 的 DEBUG 条件。

## 已确认的合并前遗留：主标签离开仍播放

`RootView.swift:272–286` 用 opacity 保留 Creator。底部切换主标签不会触发行的
disappear；`AIAssistantView.swift:439` 只更新 model page active，`:484` 动作互锁未
纳入 isActive，`AIAssistantModel.swift:4080` 的 message binding/current 也未含此状态。
`ConversationMessageView.swift:409/422` 因此仍认为音频来源有效，原生播放器可继续播。
前版 Creator 音频卡同样依赖 disappear，所以不把此项称为 4d 新回归。

已即时回报唯一 Swift 作者，并要求用真实 RootView/主 tab 与自有静音 WAV 先取 RED。
修正应以单调 page generation 永久作废旧动作 lease；稳定 media owner 可保留位置，
返回不自动恢复。内容 prepared scope 与动作代次分开，避免暂停一次就销毁正文、
选区或代码横偏。Mac 正在另一个 253 小检查点处理，未提前记为通过。

下载 gate 的同 part 元数据替代任务只作为未证实候选：正式产品是否会在该阶段更新
此元数据尚无决定性调用证据。普通滚出屏幕不会必然取消任务，因为列表使用 VStack；
不能把该假设报成现场复现或新增 P2。

Mac 报告 252 已保数据安装并启动，但本端没有执行该安装或读取手机内容；安装回执
归其本机记录。此次审查不扩大 Mac GUI/App 操作授权，远程发现仍按用户要求暂停。
