# 四套构建期样式：实现与验证

日期：2026-11-30；基点 `90aa4a3ca19d39dadac81e93b13c7589fa4b8583`。

## 操作与预期

修改 `MaiChat/Presentation/appearance.json` 的 `selected_style` 为 classic、soft、contrast 或
redline，然后执行原有 Android、iOS 或桌面构建，启动自己构建的测试产物。仅需修改配置，
普通构建负责生成本平台常量；不靠手工生成或连续构建两次补齐样式。

界面、Markdown 和应用弹窗呈现对应灰阶、链接/引用线与圆角/边框。移动端仍可独立选择
跟随系统、浅色、深色；桌面仍为现有浅色应用主题。照片、视频、QR/PDF 数据、远程画面及
固定暗色媒体画布不做整屏替色。没有运行时编辑入口、样式同步、业务/API、权限、版本或发行变更。

## 共享生成与审查

以 typography.json 为默认语义数据，appearance.json 仅覆盖预设差异。生成器输出 Swift、
Java、C++ 和 Android 原生浅深色资源；`--platform` 隔离输出，重复生成保持同内容文件 mtime。
Python 3.9 使用 stream.open 保证 UTF-8/LF；配置全部校验和 UTF-8 编码完成后才打开输出文件。

六项行为测试覆盖：默认颜色兼容、四款实际颜色/几何差异、平台隔离、非法配置不覆盖五个
输出、未知手工预览 ID、同内容不更新 mtime。旧生成器真实失败后实现通过；审查追加非法
控制字符/孤立代理项 title 用例再次失败，修复后通过。测试不用依赖 Windows 默认 UTF-8 模式。
原生平台构建均读取 JSON 选择，不把 --style 手工预览覆盖当作普通构建合同。

桌面兼容样式转换只处理样式模板和绘制常量，保留 alpha、选择器与 url()，不对渲染后的
用户 Markdown/HTML 全文替换。HTML renderer 所在 QtCore-only 模块不能依赖 QColor，
初次编译发现该边界后将底层转换改为 QString/正则实现，未增加 GUI 反向依赖。

## 桌面构建依赖的真实失败与修复

Windows 普通消费者为 `.cache/r311/src` / `.cache/r311/build-msvc`，正式目标无新建分支。
第一次 redline→soft：生成日志报告 soft，头文件 mtime 23:23，但 MarkdownTheme.cpp.obj
仍为 23:18，实际菜单与 Markdown 仍为红线。原因是外部源码目录 BYPRODUCT 的绝对节点
与 MSVC 依赖数据库的相对头文件节点不一致，order-only 依赖没有令同次编译重新执行。

修复：用有真实 OUTPUT 的生成 stamp，依赖两 JSON 与生成器；应用呈现/Markdown/agent
源、普通测试以及 src/main.cpp 都显式 OBJECT_DEPENDS stamp。src/main.cpp 的 inline
UiPalette::apply 也包含编译期 native palette，不能遗漏。无配置修改时 stamp 不更新。
没有通过预先手工生成、二次构建或改用户编译参数掩盖问题。

初次错误 soft 图与日志保留在 `desktop-soft-private`，不作合格预览；修复后的 gray/22px
圆角实际图在 `desktop-soft-dependency-fixed`，已亲看。新增普通 UiZoom 槽从配置读取
selected_style 与预期角色，并核对独立编译的 MarkdownTheme、UiZoom 和 popup 结果。
border_width 按原有 UiZoom 的 qRound 像素规则验收，contrast 的 2.5 对应桌面 QSS 3px。

## Android 普通产物与实际组件

正常 ARM64 构建成功，45 suites / 339 tests / 0 failures / 0 errors / 0 skipped。
最终默认 classic APK 为 1,690,754,064 字节，SHA256
`d5e03a182033e093700d7203bf7f2d944103c7fcdd755a19c4303bf3901f547a`。
原有构建的 Android-only preBuild 生成器确实运行，不改 ABI、签名或 bootstrap。

四样式分别取浅深色 16 图，共 64 张，在 owned emulator-5582 的 host-only 组件 QA 中完成；
Android writer 亲看 32 张主要图，Root 另检查代表菜单、任务、Markdown 和非空草稿图。
原生 XML 链接合同先看到 redline 两个失败，再接入资源后通过。完整正常 native MainActivity、
物理设备、真实 IM/媒体播放及全 ABI 发布仍未验收，沿用前轮明确边界。
详见同目录 `2026-11-30-android-style-presets.md`。

## iOS 普通产物与实际组件

七项非 generated Swift/project.yml/pbxproj 输入由 Mac writer 供件，Root 验证 90aa 前像及
最终 post 后导入。生成 phase 位于 MaiChatCore Sources 前，声明两 JSON+脚本输入与
Swift 输出，仅 --platform ios；四款只改私有 JSON 选择后各进行一次普通 App 构建。
经典、柔灰、对比、红线均有浅深色菜单、Markdown、非空草稿和任务图，共 48 原图；
4-up 比较图仅作比较，不代替原图 hash，Root 已查看代表比较图。

初始 classic 正常 App/Core 构建通过，三个原 UI 槽与 Typography3+inline Markdown1 通过。
最终 JSON 恢复 classic，正式 UITU 原字节复原并 touch 后正常重编，私有方法不留在正式产物。
最终七源包 SHA256 `6152f3fc7fd3a0ec649d18e843a065180a20a2f5fe22b101cea09e95452fb5cb`，
safeproof SHA256 `3f5e2055fbb4589be2e17ea4752ca495e31d014657f8fd86d039ba28a35be5bf`。
MoveContactGroupDialog 两处固定圆角和 plain quoteAccent 遗漏经审查补齐并正常编译；既有
四款图未打开该独立 dialog/plain quote/link，不冒称这些晚修分支已实际重新截图。

## 证据与交付范围

日志、源/产物/截图清单与私有取图 TU 在 `.cache/build-style-presets-20261130/`，Android
记录在 `.maiagent/android-style-qa/`。生成器无效配置的失败、桌面实际 stale 图、修复后
正常消费者、私有 capture-only 消费者分别记录。最终 default classic 的源及产物绑定收据
完成后追加；没有替换用户安装的 App、物理设备操作、签名补救或公开发布。

配置基础阶段的 Windows 最终正式 Main194/0/2skip、UiZoom21/0、MarkdownView34/0、
Renderer21/0、Task13/0；正式两个取图 TU 已精等恢复并 touch 后重新编译。
默认 classic App 191,078,400 字节，SHA256
`4f1b4a1090de35a614d9446b424495b7dcd8d2fa79e99ffa831ae7439d602c97`。
staging/ZIP 解压目录 smoke 均0，PID22072/45784；无改动的再次构建0.541s，Ninja no work。

2026-12-01 用户认为初版观感不佳，随后批准更轻的聊天/任务设计预览，并要求移除聊天顶部
“创作中心/工作助手”文字及保留回退。配置基础与这次视觉调整分开提交；此记录中的旧预览
仅为基础验证，不代表新设计的最终验收。视觉试用的验证与回退记录另列。
