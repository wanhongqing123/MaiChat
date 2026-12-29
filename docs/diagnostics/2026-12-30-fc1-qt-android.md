# FC1 工作站文件卡片验收记录

2026-12-30 凌晨（北京时间），Windows 11 x64，基线 `origin/main` 为 `957351781e15196a607ac4fb9778066c1de3cfb6`。本次实现为 `16baa120085d26ce251b491eedff29ec92aa00fe`。

## 复现与预期

1. 同账号授权后，分别从手机输入和桌面发起一次多文件修改。对同名不同目录的文件各发一个 FC1 progress，桌面使用 desktop-UUID。每个文件应独立收起，桌面只读记录不生成输入、任务或回执。
2. 点击标题行展开修改、新增、删除及重命名。修改展示增删计数、行号、上下文和红删绿增，长行横滚。新增和删除展示原文，保留字面量 +++ 和 @@。改名显示前后路径。拒绝和失败不显示成功计数。
3. 展开其中一个文件后追加消息、刷新历史。展开状态应保持。详情未归档时重新展开重试，换授权或响应五元组不匹配时不得使用旧正文。旧 remote-im-diff-*.html 跟随普通 HTML 附件预览和完整性检查。
4. 合并公共层后，需用真实工作站验证上述收发、详情响应、历史回放及断线重连。

## 定位和处理

原有工具按相邻步骤分组，详情读取依赖本地输入和命令字段。桌面发布的步骤没有对应输入，旧 HTML 预览还按文件名创建专用界面。Qt 和 Android 现在把已发布文件单独投影，按授权查询 device/grant/session/turn/item，区分 content 与 command/output。路径仅作文本展示。文件详情在展开时读取，归档由源端负责。没有 file 的旧工具保留原有路径。

## 验证和边界

- Windows MSVC Release，Qt 6.12.0，产品版本 7.1.21。复用 r311 构建，核对提交、Qt 补丁及 Codex 固定版本。main_window_layout_test 在 100% 和 150% 各通过 8 项，覆盖文件卡片、只读正文、会话、历史和路由。file_preview_dialog_test 通过 20 项。以上包含 Qt 初始化和清理。截图检查通过。
- 运行库检查覆盖 38 个二进制文件和 504 个 PE 导入项。打包目录和 ZIP 解压目录的 134 个文件逐一比对一致，核对 46 个连接器文件。限系统 PATH 运行两次 `--smoke`，进程 48528 和 47084 均从各自目录加载 WebRTC 并返回 0。未替换现装程序。
- 本地验收用 `MaiChat-win64-v7.1.21-20261230-16baa1200.zip`，SHA-256 为 `465c1016329a7e0a54fe52d7ec887ac3295c392423315f5acea08556e943e4e4`。主程序 SHA-256 为 `3df4733b5e5d01b4a5786347e9b692eba9ca7e8fd071dc9a29a0db7fe4811303`。构建记录和截图在本机 `.cache/fc1-1230/` 的 verification.json、run3 和 mobile 目录中。
- Android 使用 JBR 17 运行离线 `:app:testDebugUnitTest --tests "*Studio*" --tests "*RemoteIMGitDiffDisplayPolicyTest"`。Windows 上缩短临时目录后 SQLite 可恢复详情。JUnit/Robolectric 通过 46 项，未启用 MAICHAT_STUDIO_LOOPBACK，跳过 1 项本地模拟名册测试。覆盖按需读取、缓存恢复、非法路径及回包、历史更新、独立展开和附件完整性。未运行模拟器，未安装或验证 Android 真机。
- 本次未改服务端和公共 C++。基线中的 mai_studio_command_card 仍只接受命令并拒绝 desktop- 前缀。Qt 文件卡片测试直接输入约定的工具卡数据。真实 FC1 链路需合入 mac-maichat 的 mai_studio_merge 输出 item.file 及详情校验输出 item.content、item.truncated，允许查询已发布的桌面文件。未验 macOS 和跨端端到端。
