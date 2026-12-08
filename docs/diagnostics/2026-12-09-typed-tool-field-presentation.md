# 普通工具展示值与真实字段续页入口

2026-12-09，macOS arm64 / Qt6.12.0，消费9fe466af后。用户要求Creator与IM同一展示组件，不能把Core工具片段伪造成Tencent frame，也不能将“更多”仅接到已截断的本地字符串。后端继续使用已有MaiToolDetailQuery/Page与真实message/part身份。

## 一条展示路径

新增普通UI值ConversationToolPresentation与typed field/request：真实messageId/partId、toolName/displayName/state/detailSummary/note、字段text/button/visible/canLoad/enabled/invalidUtf8。没有thread、SDK消息、权限token或新wire格式，也没有offset/revision/预算或页累积器；这些只在原来源backend维护。

AgentToolDetailRow导出现有displayFields四项input/cwd/output/error，并保留fields三项input/output/error用于实际后端请求。旧refresh(QJsonObject)使用同一个project转换，然后与新的typed refresh共用唯一控件更新循环。完整参数拆分和工作目录推导继续使用原parametersText/workingDirectoryText，不复制另一套逻辑，也不把派生cwd发送给只接受三字段的backend。

历史命名RemoteIMToolCardWidget增加setPresentation普通入口，使用同一AgentToolGroupWidget/AgentToolDetailRow刷新。IM captured-card适配保留原card()元数据与已捕获文本的UI展开；Core typed入口不要求SDK格式，card()为空，More回真实ConversationToolFieldRequest到Actions.loadToolField。两种来源共用applyPresentation和同一控件，不是两套renderer或Creator样式开关。

字段选择在追加后保留。字段菜单也使用ActionPopup与消息源guard；它是已准备的可见切片，不冒充原始backend字节，所以不为已规范化/无效UTF8切片添加“复制原始数据”。普通消息原文复制保持独立。保留页重绑会刷新工具字段交互lease。updateToolPresentation拒绝不同message/part的旧结果，也不让typed fragment被旧SDK卡更新入口切换来源。

## 真实边界验证

独立低层Row测试32/0，新增普通Core工具值，SDK flag/card JSON保持空；字段完整显示9000+字符，不再二次卡到8192。More传出真实message/part/Output，源失效时不调用；host更新同控件并保留选区，错误part不能覆盖。该用例是组件callback控制，不代报真实backend。

另建conversation_tool_backend_test，刻意作为独立集成消费者链接Core；原Row测试仍只链接低层展示库，未以集成测试掩盖依赖。集成用真正Core ID生成器、纯内存正式Store与maiReadToolDetail：同一已存工具输出按0/4096/8192读取三页，每页<=4096字节，保持同revision，最终原文包含REAL_BACKEND_TAIL且无重复/缺失。读取实际在worker，UI只合并已解码快照；同一card/字段选区保留，收尾More隐藏。3/0，不执行模型、工具、SDK或真实数据文件。它不代替Creator/Remote来源适配器的完整验收。

正常OFF/OFF的maichat、MainWindow、Creator retry、Agent panel及两个组件目标编译链接通过。只运行未show/offscreen控件/自有Core读取；未进行Cocoa窗口、桌面抓取、用户App安装/重启。证据在 `.cache/shared-message-layers-20261208/typed-tool-*.log` 与tool-backend-*.log。配置检查仍保持无App/Agent/SDK上行边与十个实现文件唯一owner。

公共Row头也声明普通ForwardPreparer/HostBinder别名供MainWindow注入真实预览、保存、accepted-contact forward动作；它不是内容工厂。具体Host绑定的小范围由Windows协作者按明确释放范围接线，不允许Panel反链整个remoteUI。媒体pending/ready原位更新是后续单独检查点；本提交不称全部renderer已迁完、群聊已后台化或a985/用户App已更新。
