# Android 视频进度拖动预览

用户已明确采用桌面交互：按住进度条拖动时画面、时间随目标变化，松手精确定位，保留播放/暂停。Root 负责 Android，Mac 负责 iOS，共享 Media 核心变更必须先协调；此轮 Android 不需要改共享核心。

现有 Android 本地/云盘 VOD 都使用 MainActivity 的 MaiVideoPreviewDialog + MaiFfplayVideoView。进度条 move 回调为空、只在 stopTracking 时 seek，500ms poll 还会用旧时钟覆盖拖动时间。共享 ffplay 已支持 paused seek 画面、最新请求覆盖、seeking/seek_target_us；JNI 暂只返回前五个字段。

设计复用原播放器：用户目标时间立即显示；首个可用预览立即 seek，后续每150ms最多提交一个最新目标，native busy 时保留最后目标而不反复打断云盘读取；松手取消待发预览并提交最终目标。Seek 自身保留 paused 状态，禁止通过 play/pause 模拟预览。JNI 状态追加 seeking/target 两字段，旧五字段位置不变。优先该方式，逐 move 无限制 seek 会打断读取，单独缩略图播放器会引入重复解码/会话，两者均不采用。

取消触摸不当作正常松手；stop、换片、detach、replay、倍速换句柄前作废预览 generation，所有延迟回调必须核当前句柄/活动播放器。进度 UI 在拖动时显示手指目标、native pending 时显示实际请求目标、落定后显示实际位置；目标反馈不能当成解码成功证据。

已支持独立全屏与手动横竖切换；未发现 Android 播放 PiP/浮窗或对应 manifest 声明，不新增浮窗。浮动倍速选择器不是播放浮窗。核对其布局时保留原会话/句柄，关闭返回原页面和草稿。

验收用 owned 动态视频，经普通 MainActivity 本地打开入口、真实 SeekBar 触摸和原 JNI/Graphics 渲染，暂停/播放中均证明松手前实际定位及新帧，覆盖快速反向、最终位置、取消和关闭/换片。另验证共用 Cloud VOD 播放路径；无法运行的部分明确保留边界，不能将工具接受 seek、目标标签或 noJNI 组件图算成画面证据。无需真实账号、Cloud 用户文件、付费任务或新增权限。
