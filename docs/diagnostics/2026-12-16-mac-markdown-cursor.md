# macOS 消息光标核验

2026-12-16 18:27–18:30，macOS 27.2 arm64，源码 922b7b05d，桌面部分为 5aaa28a89。复用 mac-local-history-20261209/build。用隔离窗口把鼠标移到文字、右侧空白、消息间距、网址与本地文件引用，再切换和清空页面。工具字段检查正文和留白，并复测长字段改宽。

Cocoa 与 offscreen 的正文工字、留白箭头、链接和本地引用手型、换页光标复位均通过。两种环境下 MarkdownLayout 分别 29/29、MarkdownLabel 16/16，工具字段与成员绑定选例分别 4/4，双缩放长参数选例分别 4/4。计数含测试初始化清理。未复现 Windows 离屏报告的编号宽度异常。

MarkdownView 离屏 42/42。Cocoa 的光标、链接及代码横滚选例 5/5。完整 Cocoa 跑两轮均停在 actionPopupOutsidePressDismissesWithoutChoosing，首次采样位于 ActionPopup::exec，二次限时 22 秒。该用例独立重跑 3/3 通过。另有一个剪贴板用例要求离屏环境。不能宣称完整 Cocoa 套件全通过。本次仅验证，未改桌面代码。

构建目录内主程序 SHA-256 为 d541f856b711bbe8ecb9addfacffa076a07a0ceeb31a6c334c8af4df0c9be030，Cocoa --smoke 退出 0。日常 /Applications/MaiChat.app 仍为 77218，未安装发布。
