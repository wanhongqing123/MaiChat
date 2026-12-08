# 共用消息展示库的实体依赖边界

2026-12-08，macOS arm64 / Qt6.12.0，基于789bd0fb8。复现：独立消息行测试原本链接整个 remote_im_desktop_ui；该库已经依赖 maichat_agent。Creator 若反向链接 remoteUI 来用共用行，会形成静态库环并带入 App/SDK。期望同一共用行测试只链接实体低层展示库，IM 与 Creator 均向下依赖它，相关实现只编译一次。

## 改动

- maichat_performance_metrics：仅 QtCore，唯一编译 PerformanceLog。原 IM 核心和图片加载器复用同一数值状态，不能为记录解码耗时反链 IM/SDK，也没有新建第二个日志单例。
- maichat_ui_foundation：UiZoom、AppMessageDialog；只依赖 QtWidgets 和现有 Markdown。PDF 预览通过该基础库取得 UiZoom，删除屏幕录制条和 Windows PDF 独立测试中直接编译 UiZoom.cpp 的重复归属。
- maichat_conversation_presentation：ConversationMessageView/Actions、MessageImageLoader、AgentToolGroupWidget/AgentToolDetailRow/RemoteIMToolCardWidget；依赖 foundation、Markdown、QtWidgets/Concurrent、既有 maichat_image_presentation 和 metrics。源文件路径保持不变，纯展示控件不再编进 Agent 或 App 大库。
- remote_im_desktop_ui 与 maichat_agent 共同向下链接 conversation_presentation，未增加反向链接。组件的 UI/SDK API 尚未因此自动完成通用化；这是单独分层检查点。

配置末尾检查实际 target 链接关系与九个实现文件的唯一 owner。发现 App/Agent/SDK 上行依赖或重复编译即配置失败。初版检查器曾把 FFmpeg 绝对路径中的 maiagent 目录误当作同名 target，已修正为区分实际 target/链接表达式与文件路径；保留 configure-path-observer-failure.log，不将其当作真实 Core 反依赖。

## 同一消费者的前后证据

实际 CMake graphviz 图中，conversation_message_view_test 原闭包161节点，含 maichat_agent、remote_im_desktop_ui、remote_im_desktop_app、remote_im_core、maiagent；改为只链接低层库后闭包46节点，上述五目标均不存在。物理库包含既有媒体 codec，因此系统媒体/Qt 依赖仍正常保留，不将系统 AppKit 与产品 App target 混为一谈。

新独立测试二进制22,221,040字节，SHA-256 `7855328e878b526412a48502fb3c3bd9904116e7045396668c282ca8a2dfacc0`。nm/otool未见 RemoteIMApplication、AgentController、MainWindow 或腾讯 SDK 依赖/符号。九个实现文件在配置后各只有一个 owner。

复用原正常 Release OFF/OFF 构建目录：独立行测试18/0；普通 IM 应用测试55/0，均 offscreen/不 show。maichat、MainWindow、Creator retry、Agent panel、PDF preview和capture bar测试目标全部编译/链接成功；后五个 GUI目标只编译未执行。没有运行捕获、桌面控制、真实模型请求或用户 App。Windows 的 PE/native 验证由协作者消费同源后完成，本处不代报。

证据在 `.cache/shared-message-layers-20261208/`：before/after.dot、graph-comparison.json、conversation-presentation-contract.txt（构建目录生成）、standalone-binary.json/symbols、配置/独立构建/host构建/测试日志。源未复制到第二套实现；a985冻结原件、运行 App和公开5.0.6资产保持不动。

## 接下来的接口缺口

本分层修正不把789的18/0扩大为Creator能力已覆盖。host isCurrent在点击和异步结果时重核、同fragment流更新的代码横偏/选区、真实工具字段的typed展示与后端续页，以及普通quote/permission目标仍须由组件owner单独实现和验证。不能伪造SDK/thread/approval ID，也不能用content factory或不同样式开关保留两套renderer。Creator/Remote六源仍由Windows端唯一适配。
