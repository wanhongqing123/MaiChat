# 工作站文件变更卡片布局与行号

2026-12-31，基于 main 的 68d693d71，Qt 与 Android 改动和本记录同提交。仅影响结构化文件变更，不改变工具详情权限、附件、发送及缓存。

## 现场与预期

在最近会话进入工作站，依次展开一个新增文件和一个修改文件，在窄窗口横滚代码，切到联系人再返回。每个标题可独立开合，路径、行号和代码应同框。新增、修改、改名、删除分别显示加号、铅笔、右箭头和减号，保留读屏文字。失败或拒绝不显示成功图标。新增和删除按原文显示，修改显示增删统计、双列行号及整行底色。复制源码不带行号。

改前 Qt 的按钮独自带边框，详情沿用通用工具缩进，文件名与状态被伸缩布局推开。新增回归用例看到原文实际以空格和行号 1 开始，预期以 #pragma once 开始。Android 旧版使用文件 emoji 和文字，按字符着色，行号也写在可选正文中。现改用矢量图标和独立行号区域，按照实际可见文本行布局绘制。

## 验证

- Windows 11 x64，Qt 6.12、MSVC 2022 Release。复用 7.1.26 构建，在独立目录重编修改的展示库和测试。main_window_layout_test 的 studioFileLayout、studioFileCards、studioFileArchive（直接展示和历史两组）、studioFileSnapshotOnReopen、editedFilesUseOneReadOnlyProjection 均通过。两档缩放分别 8 项通过（含初始化和清理）。150% 时测试窗口高度被 Windows 限制为可用屏幕高度，窄屏图已人工复查。暂存版和 ZIP 解压版 --smoke 退出码 0，进程号 63420、20816，38 个二进制文件、504 项 PE 导入检查通过。
- Android Release 的 StudioChannelTest 22 项和 StudioInboxTest 25 项通过，无跳过。用相同的本地测试账号归档回放四种操作，另在 360 像素宽测试画布检查长文件名和图标。首次测试目录过长导致临时 SQLite 数据库无法打开，改用短路径后通过。使用 Robolectric 原生绘图，没有向用户设备安装测试 APK。
- 本机 .cache/agy31 下 fcprior 为复现，fcview3 与 fcview3hi 为桌面验证，andicons2 为 Android 截图。Mac 和 iOS 由 Mac 端独立验收。本次未发布、未部署。
