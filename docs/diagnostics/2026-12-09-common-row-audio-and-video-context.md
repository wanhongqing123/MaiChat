# 共用消息行保留 inline 音频与来源视频列表

2026-12-09，基于 `630445a59`。Windows 协作者在真实 Creator 迁移链上取得两项业务 RED：common 语音按钮下没有 DesktopAudioPlayback，视频经正式 MainWindow Host 打开原播放器却没有两条来源列表，Next 不可用。不能用系统关联程序或改造测试列表替代旧能力。

本机先补 never-show owned 行控制：旧源已有 messageVoiceButton，但 messageAudioPlayback 不存在，2 PASS / 1 FAIL。没有点击旧 OS fallback，没有打开播放器窗口。

## 正式组件接口与实现

- common Row 直接链接现有 `maichat_audio_playback`，使用同一个 DesktopAudioPlayback / FFplay backend。按钮、duration、progress 对应 `messageVoiceButton`、`messageVoiceDuration`、`messageVoiceProgress`；播放器对象名 `messageAudioPlayback`。没有新播放器或另一个全局 owner。
- `pauseMedia()`、隐藏、来源 guard 失效和公开 `updateActions()` 重绑会暂停，保留位置且不自动恢复。晚到 permission 更新仅过期旧操作 lease，不暂停同一来源仍在播放的音频。拖动使用按下时 lease；新绑定收到旧 release 不会 seek。键盘/page/wheel 步进复用同一个 seek。
- `VideoPlayback { RemoteIMVideoAttachment attachment; QStringList playlist; qint64 startPositionUs=0; }` 是普通呈现值，没有 SDK ID、token、publication 或新 wire。
- `Actions.prepareVideoPlayback` 类型为 `std::function<void(VideoPlaybackCompletion)>`；`VideoPlaybackCompletion` 为 `std::function<void(VideoPlayback, const QString& error)>`。来源 worker 准备真实、已授权的本地路径和列表，在 GUI 完成回调。Row 对 action/attachment lease、一次完成及单飞作检查，重绑、附件改变或销毁均拒绝旧完成。准备失败保持原行并允许再次点击。
- `Actions.previewVideo` 改为接收 `const VideoPlayback&`，MainWindow Host 将完整列表和起点送入原 `openVideoWindow`。HostBinder 签名未变，来源准备回调不被 binder 覆盖。普通 IM 没有 prepare 回调时沿原来的单片行为，不替 Creator 伪造列表。
- 原播放器 `setPlaylist` 只按准备值去空/去 NUL/去重，不在 GUI 重新 stat 整页；用户实际导航时仍对选中的下一条检查存在性。没有创建另一播放器路径。

## 实际验证

正常 OFF/OFF maichat、独立 common Row、原音频后端、真实 Core tool backend 与 Host binding test 目标编译链接通过。CMake 闭包仍无 App/Agent/SDK 上行依赖，DesktopAudioPlayback 也加入单一 cpp owner 检查，当前共 11 项。

Mac 后台实际结果：common Row 44/0、原 DesktopAudioPlayback 7/0、Core tool backend 3/0。自有五秒静音 WAV 经真实后端得到 `0:05` 和前进的进度；common slider 在一秒内 seek 到约两秒，旧来源的拖动 release 不跳位置；公开重绑/隐藏/guard 失效暂停，显式点击恢复，晚到 permission 不打断同一播放。四个视频控制保留两条来源值与起点，并验证旧 owner、附件变化、销毁及重复完成不能打开旧上下文。

证据：`.cache/shared-message-layers-20261208/playback-{red,controls,final-row,final-seek-row,final-audio,final-tool}.log` 与对应 build/stdio 日志。旧 voice late-ready 用例改为自有静音 WAV、同一真实 backend 与 OS handler 零调用检查，不再把打开 OS 关联程序当作 inline 播放成功。

没有运行 Mac Host GUI test、原生视频窗口、App smoke、安装或重启；用户 App、a985 包和公开 5.0.6 原件未动。Creator 六源由 Windows owner 接 `prepareVideoPlayback` 的实际 worker 映射，其原两项业务 RED 必须沿原 Core session → Panel → common button → 正式 Host/播放器复验；本机组件控制不替代该闭环。实际 Tencent AMR/SILK 来源及原生 Mac 界面不在本次静音 WAV 控制的验收范围。

## 后续真实链路回执与 warm 更新边界

Windows owner 随后报告：同一个真实 Core session 经 Panel、普通 Host 和原播放器的两条来源视频，Next/Previous 已 PASS；fixture 没有自行构造列表。真实 inline audio 的时长、进度、离开时暂停、保位置及返回不自动恢复均过，手动恢复后继续 Playing/位置前进的原断言仍失败。

其受控 rich 候选的 trace 把余下失败定位到来源调用方：1023ms 返回 A，current/frozen lease 均为 1，位置 145564us、剩余约 4.85 秒；手动点击立即 Playing，1025ms 变 Paused，1026ms 同 owner 的 warm pageReady 第二次到达，current 仍为 1 而 frozen lease 变 0，位置不再前进。不是曲目结尾，也不是共用行 guard 误判失去 owner。来源端在 restore 首次绑定后，又为普通 warm 内容无条件重绑，触发了公开 updateActions 的正常 pause/lease 失效语义。

来源 owner 负责狭窄修调用方：A→B→A 恢复仍生成 fresh binding；普通 warm metadata/content 使用窄值更新，不无条件再绑。真实 owner/目标组成变化仍失效旧凭据，不自动 play，不用可变 epoch 复活旧操作。本组件不猜测 std::function 是否相同来跳过暂停。

本机另补 `warmMetadataDoesNotPauseManuallyResumedVoice`：真实静音播放 → 新 binding 暂停 → 用户按钮显式恢复 → 同来源正文、附件时长、timestamp 更新；保持同一 backend/按钮/action lease，Playing 且位置继续前进。共用 Row 最终 45/0，证据 `warm-audio-contract{,-stdio,-build}.log`。本次只增加该控制及此记录，未改共享产品状态逻辑或来源六源；不以本机控制声称 Windows caller 的最后原断言已修复。

## 来源调用方修正后的 Windows 回执

Windows owner 消费 `5bb9bd79b` 后报告：普通 warm 内容不再无条件重绑，原真实 manual-resume 运行 3/0，真实 getSession 受控延迟 warm 完成运行 3/0，Creator 完整运行 28/0。恢复 A→B→A 仍 fresh binding，原 Playing 与位置前进断言未放松；未改共用暂停合同，也未加入自动 resume。

以上是来源 owner 的受控候选实跑回执，修正的正式提交号尚未交付给 Mac，本机尚未消费该来源修正或执行对应原生场景。其它 Remote 错误 fallback 的 fixture 信封仍在修正后复跑，不能把 Creator 28/0 扩大为整组 rich 全绿或正式 App 已更新。用户 App、a985 和 Mac GUI 待授权边界继续保留。
