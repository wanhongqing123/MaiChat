# Qt 本地文件引用的完整显示与复制

## Windows 原生补充验证

2026-12-09，Root 在 `QT_QPA_PLATFORM=windows` 下实际执行
`localFileReferenceNativeRenderEvidence`，退出 0。已逐图查看
`.cache/core-stream-failure-20261208/file-reference-native-row.png` 和
`file-reference-native-menu.png`：同一消息行完整显示标题、`[文件]`、D 盘路径、
行号以及内联时间；ActionPopup 只含两项复制操作，没有打开或预览入口。
此槽仅渲染并关闭自有窗口，不读取或写入系统剪贴板，不打开文件。
测试 EXE SHA256 为
`d2bdbf468330b8a70808694a49ffca7d9321b1f8b00dde6705be04689c673add`。
中央构建使用 `.cache/r311/src` 的 afe1 基线加冻结源码覆盖，具体输入见
`auth-final-inputs.json` 与 `file-reference-green-inputs.json`，不是 clean-tree
安装包或用户正在运行实例的验收。此前 Document 39/0、Layout 27/0、View 38/0、
Row 46/0 的回执保留；新增原生槽不倒填这些先前计数。

## 复现与预期

时间：2026-12-09，Windows 11。源码定位起点为 `7eb0bb34`。在使用共用
`ConversationMessageView` 的消息正文显示以下原文：

```markdown
[SDK 计时代码](D:/Apollo/u3player-trial/native/engine/inc/stats/ApolloStatBase.h:141)
```

修复前仅显示“SDK 计时代码”，文件路径和行号消失。预期保留标题，同时明确显示
`[文件]`、完整可读路径及 `:141`；点击文件引用打开已有 ActionPopup，只提供
“复制文件引用”和“复制文件路径”。复制原始数据仍返回原 Markdown。

这是一条消息中的文件引用，不是本机文件访问授权。路径即使不存在或不属于当前机器，
也只能作为可读、可复制的引用显示。本次不启动文件、编辑器、浏览器、Shell 或下载，
不把 `D:` 交给 URL 协议处理，也不为 `.h` 绕过现有宿主授权预览边界。

## 根因与修改边界

`MarkdownDocument::sanitizeHref` 只保留 HTTP、HTTPS、mailto 和锚点，原 Windows
目标被清空；md4c 随后的文本回调仅保留链接标题。布局只给非空 href 建立点击区域，
因此路径在解析阶段已经丢失，右键菜单也拿不到可复制目标。简单放宽 URL 白名单会使
Windows 驱动器与 URL scheme 混淆，不能作为修复。

现在直接使用现有 md4c 的 `MD_SPAN_A` 及属性契约，增加独立的
`MarkdownFileReference { reference, path, line, column }`。它随文档片段、布局和命中
测试传播，始终与网络 href 分开。可见文字保留标题并追加 `[文件] 完整引用`。
Windows `D:/`、`D:\`、本地 POSIX 绝对路径和正整数 `:行[:列]` 均保留；尖括号包裹
的空格路径、属性转义和实体沿用 md4c。没有新增 Markdown 扫描器或第三方库。

无效裸空格链接、代码、转义字面量仍由原解析器处理。UNC、驱动器相对路径、Windows
ADS、零行号和溢出行号不产生本地引用操作；JavaScript 目标继续被过滤。普通 HTTP、
mailto 和锚点保留原有网络链接行为。识别文件引用不进行文件系统访问或授予权限。

共用消息行复用 MessageContextMenu 样式及 ActionPopup。复制在明确选择后才发生，
检查菜单打开时捕获的来源 action lease 和正文；重绑来源后旧菜单、旧按压失效。
独立 MarkdownView 复用原有菜单，并用宿主级页面/文档 epoch、真实条目 ID 和正文
检查阻止 A→B→A 恢复旧复制操作。完整路径参与实际换行、选择和复制；原文仍独立保留。

正式修改仅涉及 `MarkdownDocument`、`MarkdownLayout`、`MarkdownLabel`、
`MarkdownView` 及 `ConversationMessageView.cpp` 的文件引用菜单小范围。
未修改 MainWindow、AgentPanel、App、数据库、Core/SDK 协议或来源适配器，也没有
构造生产用 Core/SDK ID、内容工厂或文件预览入口。

## Root 执行的验证与证据

以下运行由 Root 完成。本记录的作者未执行构建、测试、GUI、IM 或 Git 操作。
Root 复用 `.cache/r311/build-msvc`，从已有消费检出 `.cache/r311/src` 的
`afe1a73b009852ed7404783e32cde08ca0806b75` 加载本任务冻结的文件覆盖层。
`sourceHEAD` 是消费检出的基线，不表示覆盖层已提交，也不证明其它未消费工作已验证。
本轮文件引用构建没有包含并行的数据库 I/O 修改。

原实现加首个回归用例，实测 `visible.contains(path)` 失败，实际可见值为
“SDK 计时代码”：2 pass / 1 fail / 0 skip。证据为
`.cache/core-stream-failure-20261208/observed-file-reference-red-native.txt`，对应 JSON
记录 EXE SHA256 `073f935f0a31d72cf3412eecbe3269dd6c7b2f647dd96a693eb12567cc66bb96`。

修改后整套结果如下，均为 `TASK_QT_PLATFORM=offscreen` 的真实 QtTest 运行：

| 目标 | 通过 / 失败 / 跳过 | EXE SHA256 前缀 | 原始 QtTest 日志 |
| --- | --- | --- | --- |
| markdown_document_test | 39 / 0 / 0 | `27e7ba08581c` | `file-reference-doc-green-native.txt` |
| markdown_layout_test | 27 / 0 / 0 | `42e3221d0a80` | `file-reference-layout-green-native.txt` |
| markdown_view_test | 38 / 0 / 0 | `36fb9d836db7` | `file-reference-view-green-native.txt` |
| conversation_message_view_test | 46 / 0 / 0 | `2d56d8cffd5a` | `file-reference-row-fixture-green-native.txt` |

上述文件均位于 `.cache/core-stream-failure-20261208/`；同名 JSON 保存完整 EXE 校验值、
命令、退出码和消费基线。`file-reference-green-inputs.json` 保存首次冻结的 13 个
源码/测试输入的完整 SHA256；消息行测试随后仅修正下述 QtTest 坐标夹具问题并重建。
覆盖路径/行列、空格/转义/实体、字面量和危险协议、布局字形和多行命中、完整选区、
真实消息行的显式引用/路径复制，以及旧菜单/按压和页面恢复失效。

首轮消息行测试为 45 / 1 / 0：夹具从 `(0,0)` 开始扫描，恰好找到首字符命中；
仓库 Qt 6.12 的 `qtbase/src/testlib/qtestmouse.h` 第 156–157 行将空 QPoint 当作
“未指定位置”，把实际注入改为控件中心，那里没有文件引用。原始日志
`file-reference-row-green-native.txt` 显示未见菜单且剪贴板保留 sentinel。这是已由
QtTest 源码和命中算法证明的事件夹具错误，不是产品引用/lease 缺陷。改为内部非空
命中并增加命中断言后，Root 重跑整套消息行得到 46 / 0 / 0；没有放宽实际复制或
来源 lease 断言。

日志名的 `native.txt` 表示 QtTest 直接生成的原始日志，并不表示使用原生窗口平台；
这些原始文件为 CP936/GB18030，须保留原始字节并按对应编码读取。复制断言只运行于
offscreen 的测试剪贴板，保存并恢复其值，没有读取或修改 Windows 原生剪贴板。

## 原生视觉验收边界

新增单独的 `localFileReferenceNativeRenderEvidence` 用例，由 Root 设置
`MAICHAT_FILE_REFERENCE_RENDER_PREFIX` 后在 Windows 原生平台执行。它展示真实共用
消息行及上述原始 D: 引用，保存 `<prefix>-row.png`；实际点击文件引用打开同一个
ActionPopup，核对两个复制选项，保存 `<prefix>-menu.png` 后关闭，完全不触发复制、
预览或文件打开，也不读取原生剪贴板。承载数据仅为现有测试的普通 IM DTO，不伪造
Core/SDK 来源身份，不创建替代消息内容组件。

上表是添加该视觉用例前已经完成的运行结果。新增用例的重建、Windows 原生截图、
逐图查看，以及最终源码提交、安装产物和运行进程核对，仍由 Root 完成并另行记录。
尚不能据本记录宣称完整 App、macOS、iOS 或 Android 已完成实机验收。
