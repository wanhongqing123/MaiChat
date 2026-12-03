# 桌面 Markdown 代码块右上复制

2026-12-04，macOS 27.2 arm64 / Qt 6.12，基线 bbd179c7a 加本提交。使用既有 `.cache/remote-tool-cards-20261202/build`，无需新依赖。

## 操作和预期

在普通 IM 或创作中心显示代码块，点击右上角双页小图标（键盘也可聚焦后按空格）。只复制该块完整代码，不包含围栏、语言名、相邻正文或另一块；横向滚动不截断复制内容。按钮短暂显示成功反馈，随后恢复；替换消息、滚动和切换会话后，按钮只作用于当前可见代码。

普通 IM 的 MarkdownLabel 和创作中心的 MarkdownView 共用按钮管理器。布局为代码文本留出小控制栏，复制目标由当前块几何及原始代码提供。可见按钮使用 QWidget 命中和无障碍名称，复用已有消息菜单的双页图标绘制。按钮池使用 QPointer 管理所有权，保留页脱离时隐藏并清空操作文本，淘汰页会释放控件，避免跨会话残留。

## 复现中发现的实际问题

- 首轮新测试中 Layout 24/1、Label 14/1，期望的 tab 被 md4c 规范化为空格。渲染/选区继续使用既有规范化 code；复制适配层利用 md4c 现有源正文指针和已判定缩进列数恢复完整 tab，不新增 Markdown 解析器或修改第三方库。
- 代码行中的 NUL 回归首次 30/1。当前内置 md4c 在 NULLCHAR 回调后还重复发原 NUL；适配层保留唯一 U+FFFD、跳过重复字节，避免复制原 NUL 或破坏行定位。原失败日志保留。
- 只读审查发现 retained page 的旧按钮可能仍可点击和累积，已修复隐藏/销毁生命周期，新增五轮 take/restore/淘汰及不同页复制回归。

## 验证

全套 isolated offscreen clipboard（不读写主机用户剪贴板）：

- MarkdownDocumentTest 31 passed / 0 failed，含 11 行缩进/引用/围栏/CRLF/未闭合块数据、空白行、NUL、截短预览。
- MarkdownLayoutTest 25 passed / 0 failed，四档缩放下复制区位于代码块内、不重叠正文视口/滚动条；保留已有装饰列表选择修复。
- MarkdownLabelTest 15 passed / 0 failed，双块、tab/空行、长行、鼠标/键盘、选区保持、消息替换和反馈恢复。
- MarkdownViewTest 37 passed / 0 failed，切换页、滚动、复制来源及控件数量有界。

Cocoa 实际产品组件定点 Label 3/0、View 3/0，已查看原生截图中的右上图标与长行滚动轨道。原生检查只核对几何/显示，剪贴板逐字断言在隔离插件完成。正常产品目标已构建；`--smoke` 的结果和二进制指纹存于 `normal-copy-smoke.json`。该入口只验正常程序加载和登录窗口，不冒充已鉴权双账号聊天。

日志、小截图及原失败证据保留 `.cache/desktop-toolbar-media-20261202/`。最终全套记录为 `copy-final-r2-qa.json`；首轮 `copy-qa.json` 及 NUL 原失败 `copy-final-qa.json` 原样保留。

## 复制边界

沿用 md4c 的 LF 换行规则和 Markdown 语法缩进规则。被语法缩进切开的 tab 以剩余空格表示；整块全为空白、没有任何源正文锚点时保留规范化空白及行数。复制内容不做围栏二次解析。截短预览丢弃原完整块的复制替代，避免把未显示的完整原块混入预览操作。未改变现有列表内代码的内联表示。

公开 5.0.4 资产未改，Windows 结果由该端消费本公共源另行记录。
