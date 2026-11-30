# 应用文字与 Markdown 呈现契约

`typography.json` 是 iOS、Android 和 Qt 的共同定义。修改后运行：

```sh
python3 MaiChat/scripts/generate-typography.py
python3 MaiChat/scripts/generate-typography.py --check
```

生成的 Swift、Java 和 C++ 文件只保存数据，不要分别修改。正文标准值为 16，
大为 18，特大为 20；说明、时间、标题和等宽代码通过角色比例派生。普通段落、
列表、引用和表格使用正文角色，Markdown 保留标题层级、强调及等宽语义。

平台适配只负责字体 API、环境更新和取整：iOS 使用 `AppTypography`，Android 使用
`MaiChatTypography`，Qt 使用 `UiZoom::TextRole`。页面选择角色，避免自行定义文字
大小。系统字体沿用平台的中英文回退；图形符号的固定尺寸、媒体画布和导出文档不
属于正文设置。字体在呈现时缩放一次，不能在富文本解析缓存内保存已缩放字体。

`font_families` 同时定义字体选择。默认保留系统字体；普通界面和 Markdown 正文可
选择 Noto Sans SC 黑体或 Noto Serif SC 宋体。字体、许可和固定上游提交的 SHA-256
清单只保存在 `fonts/`，三个宿主引用同一目录，不在运行时联网下载。Windows 还会
列出系统确实安装的微软雅黑、宋体；没有安装的字体不展示，也不复制 Windows 字体。
Noto 字体遵循随资源分发的 [SIL OFL 1.1](https://github.com/notofonts/noto-cjk/blob/main/Serif/LICENSE)。

iOS 原生列表文字通过应用的语义字体渲染，导航栏和自定义标题共用 `AppPageTitle`，
不依赖系统默认标题字体。Android 原生控件和 Markwon 共用所选 Typeface；Qt 应用
字体与 Markdown 主题显式传递字体家族，排版缓存键包含家族，切换后不得复用旧字形。

手机端可选择跟随系统；其倍率以系统标准字号为 1。固定档位不叠加系统缩放。
桌面保留原来的整体界面缩放，文字倍率再与其组合。Qt 样式使用 `font-size: @body`
等语义令牌，并经 `UiZoom::setStyle` 保存原始样式，修改偏好后重新解析现有控件。

颜色同时定义浅色与深色前景/背景，iOS 动态颜色和 Android 当前主题均读取同一份
令牌。切换时应同时检查文字、面板、表格和代码，不能只替换底色。Qt 当前的标准
浅色主题共用 Markdown 令牌；本次不新增桌面主题选择入口。

界面与 Markdown 采用白、灰、黑、红四个色系。`accent` 表示主要操作，浅色为黑、
深色为白；填充按钮的文字使用 `onAccent`，不能把同一个前景色同时用于按钮底色。
`danger` 用于错误和危险操作，成功和普通状态通过文字、图标及中性层次区分。
链接保留下划线；代码通过灰阶、字重和斜体保留语义，不改变原文或复制结果。

用户后续明确的功能色例外独立于全局主色：`messageSent` 只用于消息投递成功对勾的浅绿，
不把通用 `success` 改绿；`cloudAction`/`cloudProgress` 供云盘页面的小范围蓝色操作/进度，
不改变其他页面的主色。新增这些数据角色不等于所有平台的云盘都已接入。

`popupBorder` 与普通分隔线 `border` 分开：应用自绘弹窗使用不透明面板和清晰的
1.5–2 像素/点边框，避免与背景混在一起。Qt 的应用控件使用 Fusion 与共同调色板，
滚动条保留细圆角、无箭头样式。系统权限弹窗、键盘和系统选择器仍由平台呈现。
图片、头像、视频、远程桌面画面、PDF 页和 emoji 保留内容原色，禁止整屏滤镜。

`appearance.json` 提供四套构建期样式，Android、iOS、桌面共用同一选择：

| selected_style | 样式 | 差异 |
| --- | --- | --- |
| `classic` | 经典白（默认） | 保留当前白色面板、中性文字、红色提醒 |
| `soft` | 柔和灰 | 柔灰页面、浅灰面板、更舒展的弹窗圆角 |
| `contrast` | 高对比 | 清晰黑白文字、适度灰边与柔和圆角 |
| `redline` | 红色点缀 | 中性弹窗轮廓，红色只点缀链接、引用线和危险操作 |

例如把配置中的 `"selected_style": "classic"` 改为 `"selected_style": "soft"`，保存后执行
原有平台构建。桌面 CMake、Android preBuild、iOS MaiChatCore Sources 前的生成步骤会自动
更新本平台常量；Android 同时生成浅深色原生资源。无需手改生成文件或添加 App 内设置。
安装并启动自己构建的产物后才会看到变化，正在运行的旧包不会改变。

每个预设的 `colors`/`dark_colors` 仅覆盖需要改变的语义角色，其余继承 `typography.json`。
移动端原有的跟随系统/浅色/深色偏好继续生效；桌面仍沿用现有浅色应用主题。
`popup_border_width` 以桌面基准定义，移动端按 0.75 倍保留原有 1.5pt/dp 轮廓；
`popup_radius` 以 16 为基准，既有弹窗圆角按比例调整。非法 ID、字段、颜色、尺寸或关键
前景/背景对比度会让生成失败，不静默回退，也不覆盖旧输出。

手动验证或隔离预览可用：

```sh
python3 MaiChat/scripts/generate-typography.py --check
python3 MaiChat/scripts/generate-typography.py --platform desktop
python3 MaiChat/scripts/generate-typography.py --style contrast --output-root /tmp/maichat-style-preview
python3 -m unittest discover -s MaiChat/scripts/tests -p test_generate_typography.py
```

`--style` 是手工预览覆盖，普通构建只读取 JSON 选择；正式选择请修改配置文件。
构建 Python 可通过 CMake 的 `Python3_EXECUTABLE`、Android 的 `PYTHON` 或
`-PmaichatPythonExecutable=...`、Xcode 的 `MAICHAT_PYTHON` 指定。生成器兼容 Python 3.9 及以上，
各平台其他既有构建工具要求保持。

桌面旧 QSS 通过纯呈现颜色适配映射到所选预设，Markdown 原文、链接目标、资源 URL 和图片
字节不参与替换。固定暗色播放器保留深底反色文字，只采用对应深色弹层轮廓。系统选择器、
权限窗和键盘仍由平台决定。新增界面应直接使用语义角色；本轮没有提供任意布局/CSS 编辑器、
运行时主题编辑入口或跨设备样式同步，不能把预设选择理解为所有控件任意独立换色。

验收采用相同的中英混合样本，检查三档字号、输入框、表格、代码和长标题的操作
区域；用实际页面截图或录屏确认，测试数据通过隔离的本地测试账号/内存样本提供。
