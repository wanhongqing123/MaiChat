# 同行迟到附件与权限绑定

2026-12-09，macOS arm64 / Qt6.12.0。Remote图片来源是已鉴权临时publication，不能把JSON当文件路径。live权限也可能晚于toolPartChanged，不能用part ID冒充per ID，或重建整条消息来附审批区。

## 附件

Presentation.attachmentState为普通Pending/Ready/Failed值；默认仅按已提供的本地路径有无选择初态，来源可明确覆盖。updateAttachment(RemoteIMMessage,state)只接受同一fragment ID与附件kind，原位更新image/voice/video/file值，不改正文、quote、permission、时间或动作绑定。重复相同值为空操作，其他ID/kind被拒绝。

Pending图片明确显示“正在加载图片…”且保留缩略占位，文件/视频/语音同样有加载状态；准备好后更新同一子控件与当前点击值。失败显示状态并可用可选retryAttachment交还宿主。共享类不取token、不下载、不解析publication。来源继续负责真实cache路径授权和owner校验。

图像/视频使用已有后台加载器；内容更新代际使旧decode/fallback不覆盖新状态。上下文actionLease不因同附件Ready更新失效，便于合法forward预处理继续；媒体菜单/复制另持附件内容lease，避免复制已替换资产。改动保留同row/子控件/时间，未用空白或“准备好后首次挂row”代替Pending语义。

## 迟到权限

updatePermission(optional<Permission>)可同一行附加、替换或撤回真实普通目标/choices。只创建/移除权限子区域；工具/正文/引用/附件/时间控件保持身份。真实target/choices改变重绑动作并使旧lease永久过期；只变状态复用setPermissionState。旧按钮禁用，真实per ID独立于工具part ID；Remote缺关联时继续用独立权限实体，不猜关联或加事件kind。普通正文的内联时间可在权限区出现/消失时原位迁移，始终在气泡内。

## 实际验证

旧代码只新增Pending普通值后，原renderer实际2 pass/1 fail，仍把正在下载图片显示为“图片暂不可预览”。消费状态并原位更新后，独立低层行最终39/0。包含四种附件Pending→Ready→Failed、真实自有PNG/MP4/WAV/文档、当前路径点击绑定、重试、wrong-fragment拒绝，以及控件/正文/时间/lease身份保持；语音file URL使用测试进程内QDesktopServices handler接收，没有打开系统播放器或桌面应用。

另外包含tool先出现后附per、换真实per、撤回、旧动作失效与工具/quote/time不重建，以及普通正文时间原位进出审批区。真实Core bounded tool backend回归3/0。正常maichat、MainWindow、Creator retry、Agent panel及两个组件目标编译/链接成功；只执行未show/offscreen控件与自有Core读取。

证据在 `.cache/shared-message-layers-20261208/attachment-pending-red.log`、attachment-permission-tests.log、late-data-final-build.log与tool-backend-late-data-tests.log。没有运行Cocoa窗口、录用户桌面、发送付费模型或替换/重启用户App；a985仍为冻结原件。Host Binder小范围正由Windows协作者按明确授权接线，Creator/Remote renderer实际迁移和PC群聊后台分页尚未在本提交冒称完成。
