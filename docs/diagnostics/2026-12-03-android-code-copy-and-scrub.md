# Android 代码块复制与拖动预览续办

2026-12-03，用户说明 Mac 协作者已关机，要求继续完成 Windows／Android 自己负责的任务。当前 main 基线 `a7f09396`：Windows 列表标记选区修复 `65c096dc` 已完成代码、原生组件和正常包验证；Android 代码块复制仍缺失，既有视频拖动预览授权见 `docs/superpowers/specs/2026-12-01-android-video-scrub-design.md`，原生验收尚未闭合。

## 范围和操作

- 在 IM 或创作中心显示含 fenced code block 的自有 Markdown。代码卡片右上方显示现有复制图标；点击只复制当前代码块正文，包含缩进、空行和末尾换行，不混入正文、围栏、语言标识或其他代码块。行内代码不增加图标。
- 复用 `MarkdownContentView` 的统一代码行；单层卡片边框、右上图标区和原横向代码视口，保留流式更新时子视图、选区、用户横滚位置。点击时读取当前代码 TextView，避免复制初次绑定的旧代码。沿用普通 ClipboardManager 和“已复制”反馈，不添加权限或依赖。现有解析会将 CRLF 统一为 LF，复制遵循当前显示代码的该口径，不声明原始换行字节完全保留。
- 继续使用原 MainActivity／JNI／Graphics 的已授权视频拖动路径，用自有短片验证按住时的目标和实际新帧、反向、松手、取消及生命周期。共享 Media 核心、Mac 未提交的几何／媒体边框／复制 UI、iOS 和暂停中的 Skill 草稿不改动。

## 已有失败的定位

原生测试按坐标估算 6 秒，但 Android SeekBar 会在按下接近 thumb 时保留触点偏移。原手势从0.03拖到0.75、thumb原为0，真实 progress 为0.72；8秒视频对应5.760秒，与已记录 native5760000及黄色新帧吻合。因此新的验收必须记录实际 SeekBar progress，并据此计算目标；目标标签不作为实际解码成功证据。另一次播放器未打开尚需新的原生复现，不能凭控制器单测宣称完成。

## 已执行验证

目标为 PKD130／Android 15／ARM64 实机，720×1604、density320。日常应用仍为 `com.kongshang.maichat` 4.0.4(291)；先安装新建的 `.isolated` 292 独立测试包，不清除或替换日常应用数据。独立 APK 为1691808917字节，SHA256 `8fe989556d9f3e4d487d37325fd6203c3ad3b272ceda9b8799321347476e95da`。其产品源码为上述基线加本次明确的 Android overlay；打包时临时换入 main 的6份正式 Skill，finally 恢复暂停草稿原字节和 mtime，未把草稿打入产物。

- 代码复制新增用例先有2个缺按钮失败，修复后 `MarkdownRendererTest` 8/0；拖动控制器7/0。同一 Gradle 运行合计15/0，原始 XML、命令、源码哈希在 `.cache/android-video-scrub-20261201/` 留存。
- 原生代码卡片回调检查1/0：右上复制图标固定在横滚视口外，当前代码／另一个代码块分别复制准确，已有选区和横滚偏移保留。没有读取其他应用原有剪贴板，只读本次自有字符串。该检查使用 performClick，独立列出，不冒称真实触摸。
- 普通 MainActivity 本地视频5/0：暂停和播放时正向、快速反向、松手，取消丢弃延迟目标，以及换片后旧手指／回调不能影响新片。原生 TextureView 和合成屏幕都对照自有8秒短片颜色标记，按住到目标对应帧出现后才松手。黄色5.760秒、反向红色1.760秒与实际 SeekBar720／220一致。新驱动不再用理想坐标猜6秒；原容差未放宽。
- 暂停下手动横屏、保持同一会话并关闭后恢复竖屏1/0。
- 云盘普通播放器2/0：仅 `.isolated`＋显式 localhost TLS 测试源，使用同一自有短片和真实 JNI Range／Graphics 路径；2次本地鉴权、2次Range、581076字节，OSS请求无鉴权头。未登录账号、未取用户云盘、未调用模型。临时 account_id 仅满足 Cloud 对话框所有权检查，未写 access／refresh token，结束后移除；本次专属 adb reverse 和 TLS 夹具已清理。

各项原始 instrumentation 输出、安装摘要和自有界面 PNG 在 `.cache/android-root-continue-20261203/`。已人工查看本地暂停按住黄帧和云盘暂停反向红帧，时间、暂停图标、按住 thumb 与对应解码画面一致。8秒小文件不能代表大视频、弱网或真实线上云盘压力验收。

## 真实触摸的额外排障

新增正常手机宽度的注入触摸检查，首次复制仍是自有 baseline。保留各次失败原始日志，不将回调通过等同触摸验收。设备出现 ColorOS 安装完成页及测试包间启动确认；仅关闭本次自有安装完成页、单次打开明确的测试包，没有勾选始终允许或修改全局设置。最终使用与视频检查相同的直接启动目标包内 Activity，消除 ActivityScenario 的另一个测试 APK 启动壳。

直接启动后仍失败，因此没有将系统弹层当作唯一根因。非消费型按钮 OnTouch 追踪给出决定性证据：所属窗口焦点、坐标、可见区域、enabled／clickable 均正确，`Instrumentation.sendPointerSync` 却没有送达任何 DOWN／UP；本地 SDK35 源码会丢弃底层注入的布尔结果。单独标记的 `UiAutomation.injectInputEvent(..., true)` 则两事件均返回成功，在按钮内(36,36)收到 DOWN／UP，实际复制精确代码，普通和已有选区两种状态都通过，横滚与选区不变。诊断用例1/0，不为这个测试注入问题修改产品。

另发现测试的 `scrollTo(Integer.MAX_VALUE,0)` 会使 SDK HorizontalScrollView.clamp 中 `viewportWidth + x` 整数溢出，错误偏移保持2147483647，造成自有截图代码区域空白；实测正文宽3180、视口720，实际最右偏移应2460。最终用例改用实际子控件宽度求有限偏移，保留原期望文本和真实触摸条件。注入原始事件、几何与失败日志保留。普通292安装回执在完成后补记。

最终正常触摸用例1/0，正式只保留 UiAutomation 的一条系统触摸注入路径，没有回调或另一种注入的回退。普通与已选中文字两阶段共4个 DOWN／UP 事件均送达按钮，两个阶段复制精确正文，既有选区和实际2460横滚偏移均保留。已查看正常手机宽度的自有组件图：长行尾端 TAIL_MARKER 可见，复制图标固定右上，正文正常换行，另一代码块也有独立按钮。测试 APK 最终1732362字节，SHA256 `b83894bef96e1778649629362a783bd891ff59a9a78e240059edda29f7238f19`。本次产品验证合计15项JVM、10项实机（含上述独立回调检查），未触发付费模型任务。

边界：复制 UI 验证的是 IM／创作中心共用的真实原生 Markdown 组件与当前生产绑定代码，未以两个真实 IM 账号运行线上会话；Cloud 是本机小文件 TLS 夹具。Android ARM32 仅构建，不作 ARM32 实机验收；Mac／iOS 当前关机，未用 Android 结果代替其验收。

## 普通包交付

产品源码 `06893728ab8466d5aef08f2a864ec0e8fb86c17f` 已推 main。正常完整 Debug APK `com.kongshang.maichat` 4.0.4(292)，无 isolated 后缀、`USE_LOCAL_UI_AUTH=false`，1691808913字节，SHA256 `d365c6d7b6307b7a9a7e310ef4219b50e937b3078ef7cc93dc39b70d9d122d13`。构建、源码输入、签名、两ABI各6份正式Skill均已核对，暂停中的 builtin-files 草稿已恢复原字节／mtime。

在同一 PKD130 真机先核291旧APK摘要 `f1b9838dc0b34154c187f4ba704214debece908248632769bd2dc8aa040fcfe3` 和同一签名，再用 install -r 覆盖；没有卸载或清除日常应用数据。安装后读取的292版本／base.apk SHA 与本地产物精等。普通 MainActivity 冷启动 `Status: ok`、1964ms；启动后3秒与再5秒均为同一PID27927，包所属进程崩溃缓冲未见 fatal。没有读取正常账号文件或当前聊天内容；功能手势验收使用上述同产品源码的独立实机包。

自有界面图和回执取回后，已按已安装APK SHA逐项核对并卸载本次新建的 `.isolated` 与 `.isolated.test`，删除专属设备XML，adb reverse清单为空。正式292 APK和小证据保留。Android模拟器没有ARM原生运行环境，本轮不宣称模拟器原生播放验收；桌面公开5.0.4资产未被此Android测试版替换。
