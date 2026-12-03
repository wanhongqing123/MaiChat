# 发送成功不显示回执图标

2026-12-03 至 12-04，用户圈出普通 IM 消息右侧绿色对勾，要求成功默认成立，根本不生成图标和空位；失败保留原感叹号，明确包括 iOS／Android。原有各端发送中提示保留，消息协议、投递状态及历史存储口径不变，审批业务自身的勾选不属于发送回执。

复现：发送文本或附件并等待成功，或加载已发出的历史消息。Qt 的 deliveryStatusIndicator(Sent) 返回勾选，MainWindow 创建16px图标并为它计算24px尾部宽度；Android 的 messageBubble 对所有 outgoing 无条件添加状态 TextView，占18dp和8dp间距；iOS 的 MessageBubbleView 无条件将 StatusIcon 放入 HStack。预期成功路径完全没有状态对象或额外间距，失败和发送中的现有提示仍可见，状态变化后使用最新行。

Windows／Android 由 Root 实现；iOS 已通知 Mac 在调用处分支排除成功，Mac 自行验证提交。Qt 只改 deliveryStatusIndicator 与消息行状态构造颜色，避开 Mac 的标题／底色／媒体／工具卡改动。已消费 Mac 公共批次 bbd179c7，Root 状态测试已按原补丁重新合入，无改动丢失。

原生 Windows 基线746ee01c＋新测试：成功行无状态对象断言失败1项；待发和失败历史行2项通过（连同init/cleanup日志4 passed／1 failed）。原始命令、源码覆盖哈希和日志在 `.cache/delivery-status-20261204/windows-red/`；使用真实 Windows Qt 平台、Fake IM 和独立 profile，没有付费模型请求或真实账号。

修复仅改变视图创建条件。Qt 成功、接收及原本无提示的 Pending 返回空指示，只有失败创建原感叹号控件；Android 明确仅在 outgoing 且 PENDING／FAILED 时创建控件，保留18×24dp及原时钟／感叹号，成功和接收状态没有状态子控件。既有状态数据和详情文案保留。

Android PKD130／Android15／ARM64 真机，隔离 Debug 包先跑原实现：4项中3项因成功仍创建TextView失败，等待／失败项通过；同一实际生产messageBubble工厂修复后4/0，包含文本、图片／文件／视频、真实ChatMessageList从Pending重绑Sent、原尺寸/a11y及无尾部空位。用未运行onCreate的真实MainActivity工厂和专属偏好/缓存，没有初始化账号或SDK，也没有访问正常聊天数据。已查看真实TextView绘制的自有消息图，无对勾或空位。相关JVM 21/0（图片行6、Markdown8、拖动控制器7）。

Windows 最终 f3609f919 祖先加本次明确两文件覆盖，原生状态/元信息/历史恢复/文本自然宽/6种正文底距/长文恢复共22/0，包含发送失败再变成功时销毁旧感叹号对象、文本和图片的Pending/Sent/Failed历史首帧。Mac bbd标题/三分隔/图片定点18/0也已在Windows消费。原始源码哈希、EXE SHA、独立profile、Windows QPA及Qt结果保留于 `.cache/delivery-status-20261204/`。

初次自有截图的短气泡留白另作定点排障：最早窗口曝光时正文只有8px临时宽，固定高256，外气泡93；自然布局完成后正文195×26、气泡223×42，恰好HFW26+padding16，未改任何产品高度代码即通过。保留初始失败及尺寸日志，最终状态截图等待实际宽度/HFW收敛，已查看稳定原生图。没有以强制高度或补透明状态控件绕过问题。

iOS 由Mac提交c4203a638，在MessageBubbleView调用处排除成功，避免HStack间距；Mac报告正常模拟器UI1/0、设备版构建/核签，未称已覆盖其正在运行的物理iPhone。本机不代替Mac/iOS验收。Android普通293完整包和安装回执在生成后补记。

## 普通产物和交付回执

产品提交 `a745e69feaa0da46a2fbcd7a858e98a4201a217a` 已推 main，包含 Mac 的 bbd／a831／c420／f360 祖先，并已发给 Mac 消费共享Qt回执hunk。没有另改气泡高度实现。Android正常完整Debug 4.0.4(293)，无isolated后缀、localUiAuth=false，1691808865字节、SHA256 `3a4e5c6c0c4c7ee3f0b9febdfc32fe54d45e2c368b564bdb81148e70702d501c`。核对已装292的摘要及同签名后仅 install -r；未清数据或卸载正常App。装后293版本／base.apk摘要精等，MainActivity冷启动COLD，3秒及再5秒均PID11736、所属进程未见fatal。未读取正常账号文件或聊天界面，状态行功能验收使用上述同源码隔离包。

Windows进一步消费复制／箭头公共源，串行原生定点：本机卡片与字体／箭头33/0，远端完整47/0，无声视频完整视口／边缘resize5/0；Markdown全套offscreen Doc31/0、Layout25/0、Label15/0、View37/0，原生复制Label／View各3/0。已查看Windows自有状态气泡、七卡／窄窗、Label／View复制图。逐字剪贴板检查在offscreen内存剪贴板完成；原生复制检查几何／显示，不读取用户原剪贴板。

同一a745正常Windows OFF/OFF构建完成，windeployqt及3二进制116导入检查通过。私有ZIP `MaiChat-win64-v5.0.4-20261204-a745e69f.zip` 为262099193字节，SHA256 `41a9bba0279fb7030b69bd4fb7d08d296cbef6edd100578e88dea091e020735e`；EXE191220736字节，SHA256 `78fad3d7c25f769a2746e8dfd3ff07eb9464e2bdd4bbbd338380a7514b26152e`。staging／真实ZIP解压87文件、37PE均精等、无缺失依赖；各自仅System32 PATH启动--smoke，PID63668／41344、退出0、实载模块来自各自包。6份正式Skill在两份独立PE载荷内精确核对，未混入暂停草稿。此为私有正常包验证，不替换公开5.0.4资产、不创建draft，也没有覆盖用户正在使用的桌面App。

隔离Android两包已按已装SHA核对后卸载，专属设备XML和端口映射已清；临时APK副本清理3385355530字节。Windows本任务staging、ZIP展开和临时profiles已清理874698473字节，保留原始ZIP、小图和回执。普通293 APK保留，上一292 APK仅作用户验收前回退原件，验收替代后再收口。Root原Skill草稿及既有Qt/目录WIP未提交或覆盖。
