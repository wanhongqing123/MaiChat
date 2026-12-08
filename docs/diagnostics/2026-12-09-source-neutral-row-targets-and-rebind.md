# 普通引用/权限目标与保留页动作重绑

2026-12-09，macOS arm64 / Qt6.12.0。Creator/Remote review指出旧行需要SDK quote/approval字段，且只给isCurrent没有重新绑定入口会在A→B→A后永久禁用，或让读取可变身份的旧异步动作复活。此检查点不把这些问题归为控件已销毁。

## 目标值

共享行新增普通 Quote(targetId/sender/digest)、Permission(targetId/choices/state)与PermissionDecision(targetId/choiceKey)。targetId和choiceKey均由真实来源提供，渲染器不要求SDK格式、不生成approval-/thread等假ID、不解析Core或SDK wire枚举。choice的Approve/Remember/Reject只决定相同IM按钮视觉；标题和实际decision key由宿主给出，能保留Core会话授权与IM前缀授权各自真实语义。

message中的SDK专用quote/approval字段现在不参与渲染。普通IM适配在MainWindow验证原协议后投影普通值；决定回调还核对原target及allowed action再调用原发送入口。Creator可传真实msg_/per_目标，不经过IM发一圈或写回一份假消息。

只增加普通值后、旧renderer尚未消费时，两个自有Core目标控制实际2 pass/2 fail：SDK字段保持空，普通quote/permission值有真实来源ID，但旧UI没有引用块或审批按钮。消费普通值后同控制通过。权限状态使用setPermissionState原位替换权限子区域，正文/附件不重建；引用快照按PlainText显示，不将原文当HTML。

## 重绑与时间

- updateActions(Actions)用于页面激活/绑定变化，不用于每个文本delta。它增加UI动作绑定epoch，重绑现有正文交互和新菜单；不重新parse/body建行，阅读状态保留。
- actionLease()返回当前绑定的快照。菜单、延迟quote、原文动作和异步复制均捕获该快照；重绑后旧lease永久无效，即使相同布尔source predicate在ABA后又返回true。原始数据QAction也更换绑定，旧借用动作被禁用并延迟销毁。
- 新动作可用与旧任务失效同时成立。宿主后台详情/预览也可捕获actionLease；它不替代原后端的account/owner/turn/revision校验。
- setTimestamp原位更新末片注记/附件内部时间。源适配器将旧末片时间清空、给新末片设置时间，保持同logical消息仅尾片显示；相同时间或权限状态的重复更新为空操作。

## 验证边界

独立低层消息行最终31/0，包含原有控制、两个普通Core目标、图片/文件ABA异步结果、旧菜单与新动作、正文身份/选区、逻辑尾片时间移动、权限状态不重建正文、延迟quote旧回调不复活。所有控件未show，事件由进程内sendEvent交付；剪贴板是offscreen测试自己的。a985和用户App没动。

maichat、MainWindow、Creator retry及独立行目标正常OFF/OFF编译/链接成功；GUI目标未执行，原生效果仍需用户允许后验收。日志位于 `.cache/shared-message-layers-20261208/opaque-target-{red,green}.log`、rebind-tests.log及build日志。本检查点尚未补完通用工具字段的typed分页入口；不称Creator/Remote renderer迁移或PC群聊后台分页已完成。
