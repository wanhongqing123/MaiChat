# 同片段流式更新的阅读状态

2026-12-08，macOS arm64 / Qt6.12.0。组件review指出：789虽然保留同一正文widget，updateText仍调用setMarkdown，后者清空代码横偏和选区。只验证widget identity不能证明阅读状态不跳。

## 同一控制RED→GREEN

自有未show消息行中放置未闭合围栏长代码，使用实际鼠标事件将横向滚动条移到右侧，选中可见的TAIL_MARKER；对同一fragment追加第二行。两项控制旧实现实际2 pass/2 fail：已有选区变空；不预选而在更新后相同位置选字，得到89012345678而非TAIL_MARKER，说明横偏确实被重置。这不是源码推测，也未抓取用户桌面。

MarkdownLabel新增updateMarkdown用于同一片段的前缀追加。它在原source键下归还旧布局缓存，保留宿主本地代码横偏，并由新布局钳制有效范围；缓存不共享横偏。已有选区在相同渲染切片仍一致时保留；流式闭合Markdown导致位置变化时，仅对唯一相同切片重定位，无法明确映射时不猜测选取别处。非前缀替换仍走setMarkdown清空旧阅读状态，不能用此入口替换logical owner/fragment。

共用行updateText已使用此入口；时间、媒体、引用和权限行没有重建。新增整段替换清除选区控制保留，最终独立消息行24/0。实际事件仅由本测试进程sendEvent交付到未show控件；位置由同主题的独立布局测得，以更新前后同一可见坐标选中的真实文本作为断言，没有改选区/横偏内部字段强行造绿。

正常maichat、MainWindow、Creator retry及独立消息行目标编译/链接成功。只有独立offscreen控件测试执行，未运行Cocoa窗口/桌面截图/用户App或付费模型。证据为 `.cache/shared-message-layers-20261208/stream-state-{red,green}.log` 及对应build日志。

工具字段typed分页和非SDK quote/permission目标接口仍是后续独立检查点。a985冻结原件与公开5.0.6保持不变，用户App没有被重启或替换。
