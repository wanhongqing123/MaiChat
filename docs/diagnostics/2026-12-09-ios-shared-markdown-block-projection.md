# iOS 完整 Markdown 块语法消费共享事件

2026-12-09，源码基线 `41185f4db`。原消息展示虽然已共享行内 md4c，`ChatView.parseMarkdownBlocks` 仍逐行识别围栏、列表、表格和引用，表格测宽还重新解析行内文本。因此此前不能说 iOS 完整块语法已与其它端共用。

## 复现与实际变化

先将旧生产函数、原数据声明及 helper 原样抽取为 Foundation CLI 对照，仅省去 UIKit 表格测量。源码 SHA 与抽取方式留在 `legacy/input.json`。实际运行六个控制：波浪围栏、长围栏里的短反引号、Setext 标题、缩进代码、转义 pipe 表格五项 FAIL，普通列表 PASS；这是旧函数的逻辑对照，不是正常 App 或原生 UI 验收。

新 `MarkdownDocumentPresentation` 直接消费现有 `maiMarkdownParse` full-mode 事件，不改 C API、md4c、移动桥、JNI、Android、桌面或 Core 协议。Swift 在回调期间复制 text/href/language 及 headingLevel/listStart/listTight/alignment；仅 enter 事件拥有块元数据，leave 的零值不覆盖它。非零解析状态丢弃所有部分事件，呈现层只允许原文字面量 fallback。

块、列表项、表格单元和引用直接持有已经解析的 AttributedString runs。`ChatView` 删除旧块扫描和全局行内字符串字典；表格宽度直接测量已解析文字，不再走 inlineText。紧列表中 md4c 不发 P enter/leave，投影只在真实子块之间给文本事件建立段落容器，不跨代码或嵌套列表合并文字，也不重新识别 Markdown。

引用内的标题、列表与代码保留为块。提示框只在 parser 给出的字面源位置识别原 marker，拒绝转义、entity、code、link 和强样式 marker；正文与会话预览消费同一棵值树。原预览对转义/粗体 `[!NOTE]` 的误识别另取得实际两条失败后修正，没有重构字符串再解析。

文档内 block/list-item 使用稳定 ordinal，重复解析和流式追加的既有前缀不因随机 UUID 重建；这些只是局部 UI identity，不是 SDK/Core ID。解析和块构造仍在现有后台 prepare/cache，SwiftUI 的 task 取消与 source 匹配继续拒绝过期准备结果。

## 原文、代码和链接边界

原消息复制仍读原消息，文档也保留 source；不全局 trim。仅剥离真正位于开头的既有传输 marker，缩进代码的前导空格归共享语法决定。代码使用 C 头声明的 CRLF→LF、容器/围栏缩进及未消耗 tab 规则；复制保留解析出的完整代码。显示只省去一个终结 LF 的空行框，不删除用户其它空行或尾空格。

共享解析器在表格 code run 中保留的反斜杠也直接保留。首版测试把该已解析 code 期望成再次 unescape，核到真实共享输出后只修正这条 fixture 预期；没有加平台专属解码规则。首版投影另捕到紧列表正文未挂入块、粗体提示 marker 被误认，原失败日志保留。

用户提供的异常单/双反引号原文另有回归：保留原文和全部关键文字，不靠正则删除 marker 或伪造合法 Markdown。Windows 文件引用 `[SDK 计时代码](D:/...h:141)` 在 iOS 完整投影中保留真实 link target；本批不改 Qt 的 URL allowlist，也未验证该路径的系统打开行为。

## 验证范围

- 真实生产 Swift/Foundation 三文件加原 C/vendor 实现独立编译，XCTest 实跑13项、0失败；覆盖长/波浪/未闭合围栏、原始代码空白、容器内代码及其前后紧列表正文、松紧/非1起始列表、任务项、表格转义 pipe/code pipe/alignment、setext、嵌套引用、实体/转义/HTML br、同文不同样式、稳定 ID、借用属性生命周期、原用户文本和文件引用。
- 模拟器 arm64 正常 App 后台 Debug 构建通过；Core 测试包 build-for-testing 通过，仅编译，不执行 iOS/UIKit 测试。最初 generic destination 同时请求 arm64/x86_64，在既有 OpenSSL 构建配置失败；没有据此改 Swift 或第三方库，改为显式 arm64 复用现有缓存后成功。旧缓存早于本任务，不删除。普通 Source 消费仍是原消息/part，不给 UI ordinal 赋予执行权限。
- 设备 arm64 Release 无签名后台构建通过，另记 `device-build.log`；不安装或启动。

证据统一位于 `.cache/ios-shared-presentation-20261209/`：`legacy/{input,build,result}`、`native/{initial-results,preview-red,final-results,production-inputs}`、`simulator-*-build.log`、`core-tests{,-final}-build.log`、`{simulator,device}-delivery-build.log`、`build-receipt.json` 与 `source-scope.json`。XCTest overlay 路径等编译前提错误不计为业务 RED。

没有启动模拟器、运行原生 GUI、录屏、读系统剪贴板、触发付费模型或操作用户手机/Mac App。a985、Windows 私有包、正常 Android301 和公开506资产未改。原生布局、选区、代码横滚/复制及可访问性仍须在现有用户许可边界内实际验收；不拿 Foundation13/0 或测试包编译替代它们。

iOS 的 Creator/IM 消息壳、菜单和每条消息旧 footer 仍未全部迁为同一组件；本批仅收口完整 Markdown 语法和既有共用正文的值投影，不宣称用户最初的全平台消息界面合并目标已经完成。

`ChatView.before.swift` 仅留作原生验收前的原始实现/回退参考；legacy抽取与CLI产物均只在任务cache，不进入产品构建。Debug模拟器使用小stub EXE与MaiChat.debug.dylib，回执同时记录真正逻辑dylib和MaiChatCore.framework，不拿stub的SHA代替完整逻辑身份。

## 独立 review 的 sourceNote 范围修正

`4c8ba8d36` 后 Windows owner 的只读审查发现一项 P2：在通用 Paragraph 投影中按文字匹配“此消息来自 imcli”，会把非末尾的顶层段落、引用子段和列表子段误染为 metadata/accent chip。对方仅审源码，未代跑 Swift 或原生 UI。

本机先补 A=`此消息来自 imcli\n\n后续正文`、B=`> 此消息来自 imcli`、C=`- 此消息来自 imcli`，以及真正顶层末尾提示的正控制；测试字符串包含真实换行。同时覆盖 entity、后续 divider 和强样式边界。生产代码未改时17项实跑得到5条失败，正控制保留；原结果位于 `native/source-note-red.log`。修复时另补空 markup 的负控制，不把该新增断言算入此前的5条失败。

窄修使所有通用 Paragraph 默认保持普通语义，仅在 document 的最后一个直接子 Paragraph 上投影 transport note；要求未加样式/链接、原字面 marker 和其后仅运输空白。引用/列表递归不再有该分类，也不从 entity 或空 markup 反推运输提示。保留原文与文档 ordinal，不改 C、共享解析器或原始消息。修后同17项实际0失败。

表格字体宽度测量仍是 SwiftUI body 的布局工作。本次删除测量中的二次语法解析，不代表所有字体或布局计算均已后台化。原生 UI、选择/横滚、完整消息壳/menu/footer 的待验边界继续有效。

## c5 literal gate 的前缀补全

后续只读复核发现 `c5f248daf` 仅核第一个可见 text 之后的 marker/suffix，仍允许 `[]()此消息来自 imcli`、`![](x)此消息来自 imcli`。空 link/image 不产生可见文本，text offset 分别移到前缀之后；该 offset 不是原源行起点。Windows owner 的原共享 C CLI probe 只证明事件边界，不代替 Swift 测试。

本机新增普通/带前段/带前导空格三种上下文各两种前缀的真实 Foundation 负控制，并扩展前导空格、CRLF 正控制。生产代码未改时18项实跑6条失败，保留 `native/source-note-prefix-red.log`。窄修从 parser 给出的 offset 向前定位同一源行边界，要求 marker 前只有普通 space/tab，仍保留此前顶层末尾、plain runs、原 marker 与后缀空白门禁。没有二次 Markdown 解析、改原文或修改共享 C。

同18项修后0失败；既有 A/B/C 和真末尾提示仍过。该结果是本机 Foundation 运行，原生 UI/布局与 iOS 其它消息壳任务的验收范围不扩张。

Windows owner 随后对 `69ce7dfb0` 完成独立只读复核，确认 A/B/C 与空 link/image 前缀误标的同一 P2 可关闭；窄 diff 无新增静态阻断，scope 仍仅三文件、diff-check0。对方没有修改产品、运行 Swift18项或启动 UI，18/0及平台构建仍仅归本机实际回执。此次关闭不扩大原生布局/选区/横滚、字体测量成本或消息壳/menu/footer 的待验范围，也不涉及安装、签名、用户进程或公开资产。
