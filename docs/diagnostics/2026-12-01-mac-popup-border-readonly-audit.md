# 其他弹窗边框：Mac 只读入口审查

2026-12-01。审查源码7c7e79c1c4e1e42d344fd893c1aafc0bbd708bf9；Root后续文档9da157fd不改变产品。当前Desktop产品唯一writer为house-maichat，Mac无产品patch、构建或重跑旧freeze。

用户要求：其他弹窗也检查，不能使用黑色外框。操作期望：从IM/创作中心打开消息菜单、输入＋、模型/权限菜单、详情/文件/PDF/媒体预览、通用确认和文本输入；观察初始、悬停/选择、字号/缩放刷新及关闭。外表面采用白卡片和浅灰细轮廓，媒体外壳可白色；媒体像素/backing、输入焦点、危险/选中状态分别保留其职责。其余功能区域弹窗也登记外框问题，不改变所在页面布局。

## 已有源码证据

- UiZoom.cpp:137先resolveStyle，再UiPalette::decorateStyle，最终存储maichatStyleSource；refreshText再次scale存储后的decorated QSS。
- UiPalette.h:45–55，只有maichatPopupRole=message得到1px #dedede，其余marked surface得到2px #929292。多个组件局部原本写1px #dedede，仍会被尾追加的object/property selector覆盖。不能仅凭原局部QSS断言外框浅色。
- 现有UiZoomTest::messagePopupOptInKeepsGenericBoundary逐像素断言generic深于message，并跨1→2→1缩放；本轮可据新scope更新角色验证，不能把现有绿色测试当新需求满足。
- MessageContextMenu.h两个重载都标记surface但未标message role。ActionPopup的实际面板是messageActionPopupSurface，carrier必须透明且不画框，现有shadow/content margins与action ownership/键盘/关闭路径分开。
- AgentChatPanel.cpp:819 applyAgentMenuStyle影响附件/权限QMenu，2179本地agentActionPanel；RemoteAgentPanel.cpp:866 remoteAgentActionPanel。三处局部浅边均受generic decorator覆盖。
- MainWindow.cpp:3866 conversationAddMenu；5113 imSessionBindingPanel同样未标message role。
- AgentSessionList.cpp:373/389/405的远端会话、远端设备、本地会话三菜单直接写2px #737373且没有surface marker；只改decorator不覆盖这些入口。局部菜单chrome与sidebar页面/删除handler无关。
- AppMessageDialog.cpp:56、AppTextInputDialog.cpp:46、FilePreviewDialog.cpp:184、PdfPreviewDialog.cpp:40均有generic surface；DesktopPdfPasswordPrompt.cpp:67也如此，生成文档密码提示入口属于工具关联UI，绝不输入真实密码或执行生成任务验证。
- MaiFfplayVideoDialog.cpp:201外壳/245更多菜单直接用popupBorder(true)，不走UiZoom decorator；MaiVideoVolumePopup.h:105、MaiVideoSpeedSelector.h:151自绘pen同样是深色token。修改需保持backing/viewport/opaque alpha/几何/音量倍率与点击行为，不能把媒体画面或黑色视频留白当外框全改白。

## 可复用普通driver（尚未在本轮运行）

| 入口 | 已有验证入口 |
| --- | --- |
| decorator /缩放 | ui_zoom_test / messagePopupOptInKeepsGenericBoundary、configuredStyleMatchesCompiledUiAndMarkdown |
| IM菜单/绑定/＋ | main_window_layout_test / copiesOriginalMarkdownFromMessageContextMenu、conversationAddMenuKeepsActionsAndAnchorsToButton、sessionBindingReplacesIndependentReplySuggestions、fileBubbleOffersContextMenu、imageBubbleOffersContextMenu |
| 本地模型权限/消息菜单 | agent_panel_session_test / actionPanelMatchesMobileModelAndPolicyFlow、messageMenuReplyUsesExistingQuoteAndPreservesDraft、filePickerUsesTheSameAttachmentPath |
| 通用确认 | app_message_dialog_test / infoShowsSingleAcknowledgeButton、confirmExposesBothButtons、destructiveConfirmDefaultsToCancel |
| 通用输入 | app_text_input_dialog_test / confirmReturnsTextAndCancelDiscardsIt、returnKeyConfirms、masksPasswordInput |
| 文件/PDF | file_preview_dialog_test / panelActuallyPaintsItsBackground、escapeStillCloses、draggingVisiblePanelEdgeResizesTheMarkdownPreview；pdf_preview_dialog_test / opensPdfInsideApplication、closesWhilePageIsLoading |
| 原生图片 | main_window_layout_test既有imagePreview系列，上一轮7c已有证据；只在新产品delta涉及它时补验 |

其他marked surfaces（只读清单）：Login、PasswordChange、AddContact、Broadcast、CloudDrive standalone、VideoCircle、RemoteDesktopProxy/Consent/Device、RemoteDiagnostics、DesktopCamera、DesktopMusicPlayer、MainWindow CreateGroup/FriendRequests。其marker与邻近objectName的精确行及SHA列在surface-inventory.json。嵌入式CloudDrive surface=false，不可给整页加弹窗外框。

边界：本次只读检查未宣称逐弹窗实际渲染完成。Root落局部role与新测试后冻结exact，Mac再正常consumer；保留7c/186工件、日志、501资产和iOS候选。不读用户库、无真实任务、无签装或发布。

## 补充：无surface marker的原生提示

AgentChatPanel拍照/播放/保存失败；PdfPreview无法预览；Ffplay复制/下载/保存结果及失败仍调用QMessageBox。MainWindow远控密码/警告/确认及VideoCircle举报仍调用QInputDialog/QMessageBox。以上纳入外框检查清单，权限/举报业务不变；系统QFileDialog另列。调用行号在本机/private/tmp/maichat-popup-border-audit-20261201/native-message-fallbacks.txt。不能把30个marker声明当作全量弹窗数或运行验收数。
