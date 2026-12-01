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
