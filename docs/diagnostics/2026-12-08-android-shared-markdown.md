# Android 共用 Markdown 解析与链接样式

## 现场操作与预期

在 Android 聊天正文显示以下两行，保留原始消息，不增加空格或改写标记：

```markdown
- **软解：**强制关闭 NV12 上传优化。
- **硬解 NT：**保留补 `RENDER_TARGET` 标志的候选改动。
```

预期：两个标签加粗，`**` 不显示；`RENDER_TARGET` 保留行内代码样式。命名链接与裸 URL 在浅色使用 `#0066cc`、深色使用 `#66b3ff`，可以点击且没有下划线。

## 基线证据

- 时间：2026-12-08，Windows 协作者执行 Android 需求；本记录仅涉及 Android。
- 源码基线：`871d871f`，已包含共用 `MaiChat/Presentation/Markdown` C API。
- Root 在 PKD130 / Android 15 上运行隔离测试 App；正常 App 基线为 versionCode 299，正常 APK 未替换。
- Root 已确认原生 RED：两个用例均失败；原始两行和通用 CJK 标签仍显示 `**`；浅色、深色的命名与裸链接均有下划线。
- 原始 Canvas PNG、渲染文本与 span JSON 由 Root 留存在 `.cache/android-shared-markdown-history-20261208/red-evidence`。本任务没有重复运行或覆盖 RED。

## 定位与实现边界

原 Android `MarkdownRenderer.prepare()` 调用 `markwon.toMarkdown()`，由 CommonMark Java 再次解释原文；其规则没有采用共用 md4c 的 CJK strong-closer 选项。链接主题显式设置了 `isLinkUnderlined(true)`，裸 URL 另由 Linkify 插件识别。

Android 现在将普通字符串按标准 UTF-8 字节交给 `MaiMarkdownJni.cpp`，由已有 `mai_md4c` 实现和共用 `MaiMarkdown.c` 同步输出事件。JNI 在回调期间复制文本、链接及语言字段，按预算限制输入、事件和复制字节，并限制每次创建 Java 对象所用的 JNI local references。标准 UTF-8 字节数组避免 JNI modified UTF-8 对 emoji 和扩展区汉字的编码差异；非法 UTF-16 surrogate 被明确拒绝。

`MaiMarkdownProjection` 仅把块、任务、列表起始编号与紧凑状态、表格单元格及对齐、代码语言、行内样式和链接元数据投射为现有 Markwon 节点。生产路径只调用 `Markwon.render()`，不调用其 parser 或 Linkify。`MarkdownContentView` 继续使用原有代码卡片、复制动作、选择范围及横向滚动生命周期。解析失败保留原有纯文本失败回退，不启用另一套 Markdown 语法。

Android 解析适配没有另改共用 C API、md4c vendor、canonical JSON、iOS 或 Desktop；移除了已经不参与生产解析的 Linkify 依赖。共享空白修复另由下文的 01521770 提交负责，MainActivity/历史分页及版本300另见相关验收记录。不做 CJK 正则修复，不修改存储原文，也不加入第二份 md4c。

## 共享 fenced-code 空白契约：原阻断与收口

独立审阅及本机普通 C API 最小用例确认：md4c full mode 将 fenced code 行首 tab 计算为缩进列，再以 ASCII 空格输出。`md_line_indentation` 消费原始行首空白，`md_process_verbatim_block_contents` 只剩缩进列数，当前事件没有可恢复的原始 code range。

本任务在 `.cache/android-shared-markdown-history-20261208/fenced-tabs-probe/` 保存了独立 `probe.c`、本机构建产物及 `result.json`。编译退出 0，执行退出 1；解析本身返回 0，但如下正文并不相等：

```text
fenced body:   \t  keep\tinside\n
expected hex:  0920206b65657009696e736964650a
actual hex:    2020202020206b65657009696e736964650a
```

行首 tab 与两个空格变为六个空格，行内 tab 保留。原失败仍保留。共享 owner 随后提交 `01521770345255ee165d8a28650a3388cdaa410c`，共用解析入口显式 opt-in `MD_FLAG_PRESERVE_FENCED_CODE_WHITESPACE`；未被容器/围栏缩进消耗的 tab/空格保留，部分消费的 tab 只补剩余空格列，CRLF 仍归一 LF。Android 不进行二次 fence 扫描、不放宽原断言；后续真实 structured-blocks native 槽已核对原始 tab、空行和代码正文并通过。缩进代码块仍维持 md4c 默认行为，不扩大承诺。

测试另明确保留 Markwon 行内代码已有的 U+00A0 前后装饰：正文包含比较与 JVM 精确期望直接列出该装饰，不对完整输出做空白归一化；真实 fenced code 仍按原始 tabs、空格和空行比较。

## Root 实际验证与边界

- JVM `MarkdownRendererTest` 实际 6/0/0；同批 history21、DisplayFiles3、MediaCard9、Artifact10，合 49/0/0。JVM 验证显式语义投射、块元数据、链接样式、代码 literal/选择/滚动及迟到隔离，不伪造 Android JNI parser。
- Root 在 PKD130 / Android 15 实际通过四个 `MarkdownSharedRulesInstrumentedTest`：原始 CJK/supplementary strong、浅深链接、结构块/代码原文，以及 JNI NUL/UTF-8/复制生命周期。`MarkdownCodeFontInstrumentedTest#codeFaceUsesOneCellAsciiAndBoxDrawingAndTwoCellCjk` 和 `MarkdownViewportInstrumentedTest#codeAppendDoesNotRestoreAnOffsetSupersededBeforeLayout` 也实际通过，合六个无系统剪贴板 native 槽。
- 未在正常真机运行旧 MarkdownViewport 三个会读取或覆盖全局剪贴板的 copy 槽。复制逻辑及代码原文由 Robolectric 自有 shadow 和不触碰 OS clipboard 的 native literal/span 断言覆盖，不把系统剪贴板交互称为已验；没有把“保留旧用例源码”写成“已执行”。
- `green-evidence/` 收集三组浅深 Canvas/实际合成 PNG 和 observation JSON，共 15 件，目录与摘要在 `green-native-completion.json`。图像限定在 owned 隔离包活动窗口、Activity 焦点及本测试原文；不保留其他 App 内容。

Android Gradle/NDK 构建、ADB、安装及实机操作均由 Root 持锁执行；本端只实现与读回证据。`green-build.json` 实际退出 0，隔离 green app 1754842316 字节、SHA-256 `90dded96594e2c0386f166b64208baac448709166b71559f97937bdaf8cd1c7d`；基线 `b22e40386a8f4876e54db3a9a308160cfea4c9fd` 加本轮 WIP 逐文件 `sourceRawSHA256` 可追溯，不冒称仅由该提交构建。

首个九槽 driver 在 240 秒超时，原 driver receipt 仍为失败；子 `am` 最终完整结束为上述六槽成功、三个 history 冷首手势 OEM StrictMode 失败，另存 completion receipt，不抹去超时或改写为首轮全绿。三条 history 后续仅更换 test APK、同一 green app 复验 3/0/0；每个场景先在同一 owned 窗口做较新方向真实手势预热，rows/requests/draft/anchor 不变，再开启零违规测量。冷栈均指向 MediaTek isFlutterApp/code-cache 检查；没有过滤、忽略或允许磁盘读取。详情与本地 Creator native SQL未验边界见 `2026-12-08-android-automatic-history.md`。

正常 App 299 的 APK SHA 前后均为 `a157829594fef104c8f5e367cefb1edf01dc8cbd3081c7cfa0fc9be32aac1edf`，未安装本轮候选到正常包、未读/清账号聊天或系统剪贴板。此为 owned 隔离组件及受限原生选集验收，不是正常 App 全功能、真实双账号或所有 native 用例通过；正常 300 尚未更新。

## 300 累积候选复验

后续 `green-r7-unit.json` 的原49项加typed retry13项，共62/0/0。
`retry-green-build.json` 正常完成两个 ABI 和隔离 App/test APK构建；app为1692067860字节，
SHA-256 `404475b6e09a00a2ba40f3d84022c55614ba114c3b7862379f65eb6d76415d16`，
versionCode300、local UI auth=false。原始输入逐文件SHA记录在该回执，基线695f0cf8加Android工作区，不能冒称已提交源码原件。

同一 PKD130 真机完整runner最终 **10/0**，包含原四个JNI/语义方法、代码字体、viewport、
history三项及typed retry一项。外层driver的360秒期限先超时；runner随后在360.618秒完整结束，
`OK (10 tests)` 和正常instrumentation终态保留。未改写原失败driver回执；单独
`retry-green-native-completion.json` 核包SHA、完整终态并收集41件PNG/JSON。
Root已查看本轮CJK、浅色链接、重连提示实际合成图，未显示strong星号，命名/裸链接蓝色无下划线。
正常299 APK前后仍精等，未碰系统剪贴板。正常300的保数据安装是独立后续步骤。
