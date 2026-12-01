# Android 导航渐变图标与云盘局部天空蓝

2026-12-01，Windows 11；基底 `f877bf7e0164a20b4d070beaa643808f49302039`。本轮产品与测试的原始文件 SHA、构建命令及回执保存在 `.cache/android-cloud-sky-20261201/`，提交时绑定本次 Android 文件。

用户最终要求是仅改变顶部操作图标、底部选中图标的颜色，并使用天空蓝渐变。栏背景、标题、分隔线、未选中与禁用灰色保持原样。云盘独立采用浅天蓝页面、白卡片、蓝色动作与进度；暗色使用对应蓝色面，保留正文、危险红和媒体内容。

`MaiNavigationIcons` 仅供明确的导航 glyph 使用：现有 drawable 的 alpha 蒙版着色、实例级 SymbolView shader、文字图标 shader。原控件与点击回调不变；远控连接中与不可用状态保留原来的红/灰及进度含义。`MaiCloudColors` 仅被云盘 UI 消费，不改变共享 Theme、生成 token、Core、Network。云盘构建视图提取为 `buildContent`，账号、清理、加载及媒体传输顺序保持不变。

验证：

- 当前图标要求的 RED：两 theme 选中图标仍黑，实际像素断言失败；19 个既有槽通过。历史整栏蓝色 RED 已废弃，不作本轮验收依据。
- 同槽 GREEN：`MobileSkyStyleTest` 2/0、`AIAssistantMainNavigationTest` 3/0、云盘 Dialog 8/0、Directory 8/0，共 21/0。覆盖真实蓝色梯度像素、原背景/标题/未选中灰、云盘进度/卡片/按钮/危险语义与原回调一次执行。
- 正常 `assembleDebug` 双 ABI arm64-v8a/armeabi-v7a：exit 0，20 秒左右；无临时产品 overlay。APK 1,691,882,224 B，SHA256 `6f915940a15263fd202c1f5d29f8b928662131ac30adc95cfb6cb0fe85794d4e`；435 个源码/资源/测试输入在构建后核等。版本维持既有 4.0.3/288。
- 正常修改前构建最初因 FFmpeg armv7 构建缺少 Ninja 失败；仅补构建进程 `NINJA` 环境后正常双 ABI 基线 exit 0，无核心补丁。
- Windows 自有 x86 AVD 没有 ARM native bridge，不能启动普通 ARM 产品 App。使用正常 APK 派生的私有 Java 组件宿主，保留产品 Java/资源、去掉 native/model/signature 并仅加入私有 instrumentation，绕开 MainActivity 的 SDK/JNI 生命周期；不是正常产品 App 验收。
- 该宿主实际运行两个 theme 的原组件，前后相同导航、云盘根目录/子目录槽，Root 亲看图标多色、标题/栏背景/未选中灰不变及蓝色云盘。仅合成配额、暂停任务和媒体占位，无认证、HTTP、上传下载 worker 或真实任务。相关 PNG 与 instrumentation 原始结果保全。
- 只读代码审查未发现动作、路由、状态色或 drawable 生命周期问题。仍需在 ARM 正常 App 上补运行验证；组件图和 Robolectric 不代替该项。

未改已发布 Desktop 5.0.1、iOS 安装产物、用户资料或任何真实权限/任务。

## 普通 APK 传输终态更正

正常双 ABI APK 曾单次调用 `imcli send-file`，CLI 仅返回本地任务接受；起初记录为等待 Mac 落地。随后按接收方要求只读查询该单次发送的原生日志，确认它并未持续上传：消息 7264、attempt 1、文件 1,691,882,224 B；`send:file:rejected` 在 start 后 9ms，`send:file:delivery-failed` 在 14ms。原生 SDK code **2402**，错误为“文件大小超过100M，无法发送”。因此将待接收状态更正为**发送已失败，Mac 未收到普通 APK，ARM App 运行仍未验收**，不将 CLI 接受当投递成功。

仅提取该消息的脱敏状态与相对耗时到 `.cache/android-cloud-sky-20261201/apk-native-send-status.json`，SHA256 `274a277903fe8d0863ee0f82f1283f13eb3d55b308d870cb6783d5b7f3a8dfad`，已送接收方核对。没有重发、重试或修改 APK/JNI/模型。原 APK 及其 SHA 保全；后续需使用适配本机原生限制的传输方式，不能重复同一大文件发送。

## 有界原字节 pilot 窗口

接收方有 SHA 精等的 GGUF，要求先只读测量共享 payload 备用通道。实测 GGUF 为 ZIP_STORED，data offset `186114568`、1,396,198,496 B、SHA256 `57a1085840f497d764a7fc5d346922dbde961efb54cc792ea81d694fd846a1d8`；APK 没有建议的 `lama_fp32.onnx`。只移出 GGUF 后，原字节 complement 是 295,683,728 B，gzip level6 仍为 293,150,216 B，无法作为 <100M 单件发送。测量未修改 APK，未产生或发送整 carrier。

接收方随后明确只开放首段 8MiB pilot：Root 生成六段连续 complement manifest（首段 8,388,608 B，后四段各 64,000,000 B，末段 31,295,120 B），逐段 SHA 与原 APK 区间映射齐全；跨 GGUF 洞的段记录两个 source ranges。Complement 整体 SHA256 `e047a7aa475414fa0fe5c5b02eb12f8b8f6706b059fd7c593b3c9a297818de01`。恢复要求是插回精等 GGUF 的原字节，最终整 APK SHA 与 apksigner 均通过后才安装，禁止 ZIP 重包、重签、剥 JNI/模型或改入口。

仅发送 manifest 与 pilot 各一次：manifest 3,663 B，SHA256 `07fc6b905323eeb9e47eaae565503e33b660987f188ff82558ec2801fda59416`，原生消息 7294 `resolved code0` / 509ms；pilot logical offset0 / 8,388,608 B，SHA256 `218021db16f0b7e3e199f5882d140992b53c38d6dc0087d0f571ebf88f99fff0`，原生消息 7295 attempt1 `resolved code0` / 1931ms。完整本地清单、首段与脱敏 SDK 终态在 `.cache/android-cloud-sky-20261201/transport-pilot-v1/`。

此时只确认 SDK 发送终态，**尚待 Mac 实际接收并核验首段 SHA**；其余五段未物化或发送，不能在接收方开新窗口前继续。完整 APK 尚未恢复，Android ARM 普通运行仍待验。此前整件 SDK2402 失败记录保留，不因 pilot 成功而改写。

## 余段窗口：迟到原生终态与接收待验

Mac 随后明确确认 manifest、8MiB pilot 及本地 GGUF 实收/流式 SHA 全等，并开放仅余段 1–5、每段至多 64,000,000 B、最多两个在途请求的窗口。Root 按原 manifest 原字节生成五段，逐段大小/SHA 及六段拼接 complement `e047...` 全过，未改原 APK。

段 1/2 首次发送后分别在 15.003s / 15.001s 记录包装层 `send:file:delivery-failed`，错误“IM 发送超时”。Root 先停后续派发，没有重试或取消底层请求；只读观察原请求后，发现它们分别在 25.047s / 31.654s 迟到 `send:file:resolved code0`。因此包装层超时不能冒作 SDK 终止。初始 timeout ledger 保全（SHA256 `ab45e3175d39bcfce4a7f748b1df9d3b705a4e1d69134ae985e50f819c548649`）；观察器改为由 `resolved/rejected` 决定 SDK 终态，包装层超时后仍计入在途名额。

确认段 1/2 的原生成功后，依原窗口继续段 3–5；所有五段各 `sendCalls=1`，没有重发。最终原生 `code0` 分别为：段1/msg7298 25.047s，段2/msg7299 31.654s，段3/msg7302 21.620s，段4/msg7303 30.063s，段5/msg7304 13.238s。段 3/4 同样有 15.001s 包装层超时，原事件保留；段5没有该超时。Root 用原生日志 start/resolved 绝对时间区间独立计算，最大在途数为 **2**。

脱敏发送端终态 `.cache/android-cloud-sky-20261201/transport-pilot-v1/remaining-window-native-final-safe.json` 的 SHA256 为 `2bb7180077f96ef96a4f6ba9a3cd49f076e5dfa29afb32ce77a0c9d077cc91f5`，已送 Mac。这里只闭合发送端；尚待 Mac 余段实收 SHA、complement SHA、恢复原 APK 的完整 SHA 和 apksigner 验证。未得到该双闭合回执前不安装，不写成 Android ARM App 已验收；未整件重发、重包、重签或修改源。

## Mac ARM 普通 APK 还原、安装及未登录启动已闭合

最终 consumer 包 108,908 B、17MF，SHA256 `b0fb9beb137a3c31073f743405bff91044d4741e193a8f6142beb2b85668c6c6`。Root 核验全部 payload 大小/哈希、接收方原 manifest 与发送方清单语义全等、六段各项大小/SHA、complement `e047...`、完整原 APK 1,691,882,224 B / `6f9159...`、共享 GGUF SHA 及原发送端拒绝/分段事件语义等值。还原未重包、重签、剥 JNI/模型或改入口。

Mac 曾在还原进程未完成、ZIP 尾尚未写入时过早启动验签，exit 1 / EOCD not found。该编排顺序错误的原记录保全，当时未安装；待完整大小/SHA 核验后重验 apksigner exit 0 / 1.159s，v2 true、signer1，之后才安装，不把早验失败归作完成产物损坏。

独立 owned ARM64 AVD（API37、16KiB 页）正常 APK 流式安装 exit 0 / 6.004s，guest 已安装 `base.apk` SHA 独立与原包 `6f9159...` 精等。普通 MainActivity 冷启 exit 0，Activity Manager `TotalTime=1098ms`（命令外层 elapsed 1.144s）；PID **5890** 在 3 秒及再过 5 秒两次独立查询中存活。取样见 Agent/llama/FFplay/LiteAV 原生库映射，启动 fatal-pattern 计数0；Root 与原 APK ZIP 清单核对 692 entries、26 个 arm64 JNI、15 个 armv7 JNI 和原 1,396,198,496 B GGUF 均一致，因此不是去 JNI 的组件宿主。

Root 亲看正常 App 首屏图，实际为手机号登录页。**本项仅闭合普通 ARM App 安装、未登录冷启动及原生库加载，不冒作导航/云盘登录后真实功能 E2E**；相关合成配色仍使用此前独立组件图与 21/0 作为证据。没有真实认证、推理或 Cloud 传输。详细记录见 [ARM 普通 App consumer](2026-12-01-android-normal-arm-consumer.md)，核收文件位于 `.cache/android-cloud-sky-20261201/mac-arm-consumer/root-verified/`。
