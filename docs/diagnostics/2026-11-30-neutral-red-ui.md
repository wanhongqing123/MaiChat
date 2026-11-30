# 白灰黑红界面与 Markdown 验证

日期：2026-11-30。起点：`235cb0cbcb1e40bb5b3e281372f0f59a313b7d7d`。
本轮只改呈现、共享颜色数据和既有视觉断言，不改 Core、服务、协议、权限、版本或发布配置。

## 可复现操作与预期

在隔离账号/自有样本中切换消息、创作中心、云盘、视频圈、联系人与设置；打开消息菜单、
任务列表及编辑、高级区、日历。移动端分别使用浅色与深色。输入非空草稿但不发送，查看
发送图标和选择状态。展示含标题、强调、链接、表格、任务列表、引用、代码与警告的 Markdown。

预期：应用文字与主要操作为黑/白，中性灰区分层次，错误/危险操作为红；链接仍有下划线，
代码和复制原文不变。弹窗是不透明面板，外轮廓明显。图片、头像、视频、远程屏幕、PDF 和
emoji 保留内容颜色。草稿、键盘导航、关闭、分页及任务请求行为保持。

## 实现与审查

共享定义仍是 `MaiChat/Presentation/typography.json`，经现有生成器输出 Swift/Java/C++。
字体、间距、偏好键不变。移动端保留既有浅深色，桌面仍为单一浅色主题。
`onAccent` 处理随主题反转的填充按钮；`popupBorder` 独立于浅分隔线。

桌面由 `UiPalette` 统一普通 Qt 控件与弹窗轮廓。实图发现 Windows 原生单选按钮无视部分
QPalette 角色仍显示系统蓝色，因此使用已有 Fusion 样式，再设置共同调色板；为保留原来的
细圆角无箭头滚动条，补应用级滚动条样式。没有修改 Qt 源码。媒体窗口的轮廓在内容视口外，
窗口模式留 2px 外壳，全屏视频保持铺边；透明图片用中性浅灰衬底以辨识白色透明图。

审查发现并修复：附件/权限菜单、PDF 密码框及若干普通窗口轮廓遗漏，暗色播放器错误文字
使用浅色 danger、远程通知红底文字反差不足，以及拼接字符串漏掉的蓝灰色。
Android 修复深浅色发送按钮前景、媒体转写控件、选中筛选状态及倍速/语音弹层轮廓。
iOS 修复云盘删除、远程断开/警告、语音及任务取消的前景对比。

没有添加样式实现镜像测试。旧测试的颜色预期按新视觉合同调整，保留复制、几何、像素内容、
源数据与生命周期断言。主窗口两个既有夹具前提单独修正：已移除的标题对象改查真实上下文
摘要，数据库文件前提通过现有公开路径 API 查询当前账号命名空间；Core 无改动。

## Windows 正常消费者与实际组件

普通消费目录为 `.cache/r311/src` / `.cache/r311/build-msvc`；最终 45 项桌面输入逐项与工作区
核对。所有测试通过现有 `run-tests-windows.ps1`，没有直接运行裸测试 exe。

- 最终普通 App 与 Main/Task/MarkdownView/MarkdownRenderer/FilePreview 六目标构建 exit 0。
- MainWindow 正式全套 194 passed、0 failed、2 skipped。跳过项为缺少真实头像 URL，以及需要显式
  私有录制路径的原生图片交接录像；不视为实机验证。
- MarkdownView、MarkdownRenderer、Task、FilePreview 四目标回归全部通过；既有完整槽数分别
  为 34、20、13、25（含 Qt 初始化/清理）。此前旧颜色预期失败日志保留，不称业务 RED。
- 私有 capture-only TU 使用正式组件与 App 相同的 Fusion/调色板，取六导航页、非空创作草稿、
  真实 contextMenuEvent 的消息菜单、任务卡及完整 Markdown 样本，已逐图检查。只开关菜单，
  不触发复制、真实模型或任务写操作。capture TU 保留在私有目录，之后精确恢复正式 TU。
- 原 final2 App staging 与 ZIP 解压目录均在干净 PATH、隔离资料目录下 `--smoke` exit 0，
  PID 38532/73884，SHA256 `c92a1bf41e6820b17a86023da77f8193dbd8099be8b9781ec16fe109977f9b6f`。
  该值是追加滚动条样式前的中间产物，最终绑定另列，不能冒称最新。

取图后复核发现 `copy2` 保留旧 mtime，使 Ninja 曾复用取图版 Main/Task 测试程序；Main 的
195 passed 包含额外私有取图槽，不能作为正式数量。保留该日志，随后以正式源精等字节恢复、
刷新 mtime，构建日志确认两个 TU 均实际重新编译。正式 Main 194/0/2skip、Task 13/0；原断言
未放宽。最终普通 App SHA256 为
`b7bf7e49c1f35bba9602abaa643a9e96c18064738d42f9711823a0e673558c97`，191,058,944 字节。
最终 staging/实际 ZIP 解压目录的干净 PATH smoke 均 exit 0，PID 73748/23132。隔离路径依赖
此前已验证且 SHA 精等的私有 QtCore known-folder 行为；没有修改用户资料目录或 Qt 源 WIP。

## macOS 桌面消费者

Mac 最终 45 个 canonical LF 输入逐项与 Root 核等。正常 App 与五测试目标构建通过；MD34、
Renderer20、Task13、FilePreview25、Main 定点11 全部通过。最后仅 UiPalette 滚动条样式改动
做正常 App 增量与相关真实组件取图，不重复旧套。
实际 Cocoa 菜单、Reply 草稿、任务高级/日历及 Markdown 图已检查，Root 也收到代表图；最终
滚动条图使用 App 相同 Fusion/调色板/字体初始化，较早 Task/菜单图按未变组件输入复用。

最终 App 182,659,064 字节，SHA256
`e207b19e3cf08a71e71f3bd87284a025b77b0ba4267b7ab09f64a937ac3e47b2`；独立 owned smoke
exit 0/3.213s，PID 52266。safeproof SHA256 为
`a2023eab88131b6712442419200f0a4d53da39686381b3fef5434446243c0aee`。
只读 strict codesign 检查 exit 1（资源签名信息不完整），未比较旧基线，不能归因本轮 UI；
该正常构建启动成功不等于签名发行包验收。本轮没有修改签名或发行包装。

## iOS 普通构建与边界

Mac 同伴交付 25 个非 generated Swift，Root 核对 235 before 与最终 post 后导入。
最终源码包 SHA256：`9218affef186920c11b5f5b5388660337436b53a0f90ba334ced0309484f6962`；
safeproof：`0a9fbc99c911966d654573cf17aa43f75ff3e60380a7ab9367766661b10cb39b`。
共同 Swift 的 LF SHA 为 `8ad4b09757ecbf5e3c39843a84f70360c30dba608c9ea080187b38c98ef20677`。

正常 Debug Simulator App build-for-testing 通过；正式 UI 原槽 4 passed、1 skipped，最后取消槽
再验 1 passed/10.988s；Typography 3 与 Markdown inline HTML 1 共 4 passed。remote detail 因
缺少 `MAICHAT_TOOL_DETAIL_FIXTURE_DIR` 跳过，不称通过。最后恢复正式 MySettings TU 后正常重编。
仅使用自有 QA Simulator，未操作物理设备或用户安装。最终 App debug dylib SHA256：
`e4ec88ee732e78de1bf04825be2dbb08415eed4c9a9518e06d03e2f51061100e`。

实际浅深色 Task、Markdown、工具、菜单图由 Mac 检查，Root 收到代表图也已查看。
最终任务图对应最终 25 源；较早菜单/Markdown图复用未变组件输入，不冒称所有晚改控件已重拍。
组合测试 flags 的顶部叠字来自未改的 AppUITestSupport 两个独立输出，并非本轮产品 header 改动。
系统 alert/confirmation/picker/keyboard 保留系统呈现；应用自绘菜单与 17 处 sheet 内容有明确边框。

## Android

详见同目录 `2026-11-30-android-neutral-red-ui.md`。Root 独立核对 281 项源清单无差异，普通
ARM64 APK 1,691,168,158 字节，SHA256：
`285f82f78d634e5cbfd956544608bd45d2f7ead2ed250f9f81086ab79d1688cc`。
正常 ARM64 构建及 328 个测试通过，后续受影响的语音 3 与媒体 6 窄槽通过。
自有 x86_64 模拟器的 host-only 组件包验证 16 张浅深色图，不等同正常 native App 全流程。
正常 MainActivity/JNI、全主导航、真实 IM、媒体执行与物理设备未在该模拟器验证；全 ABI 构建
受原 armv7 FFmpeg 前提阻挡。本轮不修改构建配置来掩盖这些边界。

## 证据与交付边界

私有原始日志、源清单、capture TU 和截图在 `.cache/neutral-red-ui-20261130/` 与 Android 自有
证据目录保留。原失败、修复后普通测试、capture-only 图与正式源分记，不把图片通道重新编码
后的 PNG 当原文件 hash。最终提交与普通运行产物绑定完成后追加收据。
本轮没有安装、替换、签名、部署或公开发布，没有真实模型请求或创建计划。
