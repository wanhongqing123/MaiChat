# Desktop 插图后输入延迟与 IM 局部布局

2026-12-01，Windows 11，正常 Release / Qt 6.12 / MSVC 2022。本记录与五个 Desktop 源/测试文件共同提交；构建使用既有 `.cache/r311` 普通 consumer，Git 基底仍为 `5ec41b64`，应用叠加源以 `.cache/desktop-composer-sidebar-20261201/package/source-inputs.json` 的逐文件 SHA 为准，不以旧 worktree HEAD 冒充新源码。打包前比对当前全部受跟踪 Desktop src/tests/scripts/CMake 输入与 consumer 一致（仅 CRLF 归一化）。

## 复现与根因

用户报告 IM 输入框中插入图片后继续打字，文字显示变慢。使用 Fake IM 客户端、自有临时 PNG、真实 MainWindow 输入框，在无图和插入 3840×2160 合成图后分别输入 30 个 `a`，每键后强制 viewport repaint 并处理事件；没有读取真实会话库或发送消息。

`textChanged` 热路径是 `updateComposerState` / typing 状态；草稿 fragment 只在切换联系人时复制到内存，图片与附件序列化只发生在插入或发送。未发现逐键 PNG 重编码或数据库草稿持久化，未对这些路径猜改。

决定性证据：ComposerRasterDocument 重写 `loadResource` 后直接返回 QImage，漏了缓存；Qt `QTextDocument::resource` 不缓存 override 返回值，缓存本来由默认 `loadResource` 负责。QTextImageHandler 每次绘制请求该资源，typed QImage 又绕过其 pixmap 缓存，因此反复解码完整原图及复制 RGBA。连续资源读取的 `cacheKey` 不同。

相同原始测试的实际结果（30 键累计，非每键）：

| 阶段 | 无图按键 / 重绘与事件 | 4K 图按键 / 重绘与事件 | 同一 decoded resource |
|---|---|---|---|
| RED | 9.219 / 33.054 ms | 16.993 / 2269.773 ms | 否，断言失败 |
| 首次 GREEN | 9.240 / 33.058 ms | 10.603 / 13.706 ms | 是 |
| 最终正常构建 | 10.997 / 25.369 ms | 11.245 / 14.020 ms | 是 |

修复仅在原生解码完成后 `addResource(type, name, typedQImage)`；成功结果与 terminal typed-null 失败都随文档复用，保持原 URL、原图像素与发送文件身份。Qt `clear()` 清理显式资源；草稿恢复到另一文档允许首读一次再复用。没有缩小或重编码发送原图、增加跨会话全局缓存或修改 IM/Agent 业务。耗时只作证据，自动门禁使用确定性的资源身份。

## 独立呈现要求

- 移除左栏重复的“消息” heading，保留原加号、菜单、滚动与行委托。
- 会话列表外层左 margin 20→0，保留委托头像/文字原 padding。联系人外层左 24→0，顶部 24→`UiZoom::s(4)`，倍率变更重放；不修改右侧资料卡或点击处理。
- IM 空会话仅移除“发送一条消息开始远程任务。”副说明，保留“暂无消息”和图标；没有改 Creation welcome 或工具说明。
- `QToolTip` 单独类型规则白底、浅灰 `#dedede` 1px 外框。只作用于应用提示气泡，不改 RootTint、通用 popup token、输入 focus、媒体底色或远控权限。测试仅显示已有按钮 tooltip，未点击远控请求。

Tooltip 最初 owned QHelpEvent 在离线禁用按钮/OS tooltip 动画条件下未找到可见终态，原失败日志保全。fixture 校准为同一按钮文本/锚点调用普通 QToolTip renderer，并在测试内暂时关闭/恢复动画；修改产品前实际顶边像素为黑 `#000000`，RED。修复后实际为 `#dedede`、底部内区为白，GREEN；没有削弱颜色断言。

## 回归与边界

正常构建五 target exit 0 / 50.218s，`maichat` 构建后 windeployqt 与 116 PE imports 检查通过。Windows native Main 10/0（含 init/cleanup）、Raster 9/0、UiZoom 27/0、Agent 5/0。覆盖图片资源/内存数据/失败不回退、原图路径发送、联系人草稿隔离、加号菜单/Escape/焦点、80 行列表滚动与选择、共享 Agent 输入与草稿。Root 亲看安全 owned tooltip、消息空态、联系人列表和插图后输入截图。

私有打包 exit 0 / 24.210s：staging 与实际 ZIP 解压内容 87 文件字节全等，两个位置在裸 PATH 下 `--smoke` 均 exit 0（1.584s / 1.588s），进程路径与输入 EXE SHA 绑定。App SHA256 `d1441335b6dc4a12e48dec2ea3b66a7bd14307459cb4c79e688dc6cdc1eed0f2`；私有 ZIP SHA256 `f57513af6a59add603f6d5f9edcdfbe51cc45430aeab3db9eac65423bc591829`。三个新增打包文件是正常 windeployqt 带入的 d3dcompiler_47.dll、dxil.dll、vc_redist.x64.exe；未执行 redistributable 安装。

本轮是自有窗口/合成图片复现，未操作用户正在运行的 App、用户库、真实认证/远控/任务；不据此宣称用户原会话与所有 IME/DPI 已实机验收。不改已发布 5.0.1 资产、标签或正文。

## Mac 普通构建与离屏 consumer

收到 20MF safeproof 132,413 B，SHA256 `1d7cd5635d949dba7941410a8b9e05f32636c006041058369a46e2e9ee502e9e`。Root 核验全部 20 项大小/哈希、六个输入的前后 SHA 与 `9d2b2057` committed blobs 全等、四套测试回执相互一致，以及补拍输入图使用同一 Main binary。Consumer HEAD 为 `4bee2025`，Desktop 产品 exact 仍为 `9d2b2057`。原 Mac 790 App/测试缓存已保全。

Mac arm64 正常 Release/min14.4 的实际五 target 构建 exit 0 / 29.094s；原 runner 沿用旧 17-target metadata 标签，已按实际执行参数更正并在 Mac 保全原 JSON，不将其算成 17 目标或额外构建。离屏 Main 10/0、Raster 9/0、Zoom 27/0、Agent 5/0，无 skipped；普通 cache App 在 fresh HOME、deny network/userdata 下 smoke exit 0 / 3.231s，App SHA256 `046af212d22f68420cbb450cfd97453abba69fb6dde3effce8244aa18829e981`，不是新导出包验证。

Mac 修复后 30 键累计：无图按键 0.713ms / 重绘与事件 3.862ms，有图 0.763ms / 3.283ms，resource-reused=true。本轮没有 Mac 旧产品耗时对照，不写成 Mac 前后提速。为实际输入框补图重复了一次已通过的窄槽，不重复计套件数量。Root 已亲看四张 owned 截图。详细记录见 [Mac consumer](2026-12-01-mac-composer-im-chrome-consumer.md)，原包保存在 `.cache/desktop-composer-sidebar-20261201/mac-9d2-proof/`。

这些是正常产物的 offscreen 布局、绘制和输入契约验证，**不是 Cocoa 原生 GUI 或用户 DPI 验收**。先前七个 foreground 相关 Cocoa 未过项及 standalone ActionPopup outside-loop 未重跑、未标绿；其原失败边界继续保留。iOS 安装前 CoreDevice 4016 和 Android 普通 APK 传输属于独立未完成项。
