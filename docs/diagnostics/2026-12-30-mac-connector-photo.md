# Mac 本机连接器图片预览复验

2026-12-30 北京时间 22:14 至 22:15，macOS 27.2 arm64，Qt 6.12.0 Cocoa Release。接续 [Windows 复现与修复](2026-12-30-connector-photo-preview.md)。main 快进至 25604ac30，包含 4e1f970e1，核对 MaiChat/desktop 树为 11a600b8cdef8aca88b21e2797d230eea256f1c4。未修改共享 Qt 源码或测试。

- 复用构建目录生成 main_window_layout_test 和 host_codex_connector_test。将两份测试程序复制至临时目录，把夹具放在测试程序旁的 connector/bin/codex，MAICHAT_CONNECTOR_TEST_FIXTURE 指向该文件。使用独立 HOME、CFFIXED_USER_HOME、TMPDIR、最小 PATH 和 Cocoa。没有调用实际连接器、真实账号或模型。
- 从独立入口连接夹具，在本机线程发送 960×480 双色横图。发送中和回执替换后单击缩略图均可打开同一类 IM 图片窗口，原图尺寸一致。核看源窗口、预览、缩放截图，光标偏左滚动后双色分界右移，Esc 关闭后原行坐标及 Next draft 草稿一致。
- 顺序执行 connectorImageUsesImPreview 和 connectorHasIndependentDesktopEntry。MAICHAT_CONNECTOR_ZOOM 分别设置 100 和 150，每轮包括初始化及清理均为 4 通过、0 跳过。只有独立入口用例读取该倍率，图片预览用例按其默认倍率运行两次。
- 测试窗口二进制 SHA-256 为 9f54f83db390d941140b1b20e999e4071b3452d6bef1a42b7b13facbdd4579c0，夹具为 4474c22710b4231430daab605ce3c6b6a9d67723f6b7155b14e03d04ecf7cc78。未安装、未发布。
