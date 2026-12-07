# Mac 创作中心分批历史同源验收

消费Windows端产品提交`1d4e1addbf7a489880f0d5553fdb29e818330840`。本端不重写Panel，不把Windows229/0和性能数据视作Mac实测。

操作与预期：在正常Qt面板以自有SQLite/SilentModel构造长中文表格、工具和五会话，A→B→C→D→E→A；冷页首批只投影最新6个完整message，剩余在事件循环补齐原40条页。检查消息/parts顺序、快切取消和缓存续载、滚动锚点、草稿、审批/提问、清空和工作目录变更；“加载更早”不跳过未显示条目，90条后台历史严格两页补齐。

复用`.cache/remote-tool-cards-20261202/build`，Release正常OFF/OFF配置；证据`.cache/mac-creator-batches-20261207/`。测试使用Cocoa QPA与生产Panel/MarkdownView/MainWindow、自有数据与模型替身，不读取用户聊天或发真实模型请求。构建和功能套件、性能与实图、正常App启动结果按实际补记。公开5.0.5、用户运行App与iOS244既有安装状态保持原边界。

## 首轮边界与定点复查

首轮完整Panel已通过新增分批/快切/锚点/清空/权威更新、90条后台历史两页及CJK轮转，随后停在已有`sentImagesOpenNormalPreviewLiveAndAfterRestore`。运行约三分钟后仅中断本任务测试进程，退出130，保留`panel-full.log`；不能称首轮完整套件通过。

`panel-stall-sample.txt`显示GUI在MessageImageLoader::deliver→QDialog::exec模态事件循环等待，不是history填充分块栈。未以此断定产品根因；相同未改二进制单独运行该图片用例1.141秒/3 passed（含init/cleanup）返回0。当前无确定性复现，保留首轮异常并做完整同二进制复核，不改产品或原用例断言。第二轮单槽watchdog60秒，防止继续无界等待；这是更短诊断期限，不是放宽测试要求。

首轮无PNG性能样本：32行中文5会话cold120.206ms/viewport repaint131.178ms，warm86.847/89.558ms，当前40条补齐538.831ms，retained=1。它是Mac本机当前源的样本，不和Windows原基线相减，也不是GPU呈现时刻。Mac fixturePrivateBytes返回-1，未把它冒充测得进程内存。

## 完整同源复核

未改任何产品、测试或构建输入，第二轮`panel-full-r2.log`完整217 passed/0 failed/0 skipped，78.860秒；包含首轮停顿的图片预览槽，此次正常通过。Windows229与Mac217差12个数据行：箭头字体矩阵按本平台availableFontFamilyIds动态展开，Mac3字体×2字号×3缩放=18行，Windows5字体为30行，不是删用例或跳过。

第二轮无PNG的32行中文5会话cold118.460ms/repaint129.117ms，warm79.717/82.935ms，40条全部补齐547.607ms，页面retained=1。首轮模态等待的具体触发条件仍未证实，不能因定点和完整第二轮通过而抹去原中断；原日志和调用栈保留。

## Markdown既有浮层用例边界

原同源Markdown完整套件停在`actionPopupOutsidePressDismissesWithoutChoosing`，首轮中断130；第二轮watchdog实际返回134，日志35 passed/1 failed/0 skipped/62.578秒，失败是该槽超时，非新增history断言失败。单独原槽也在10秒期限超时。`markdown-stall-sample.txt`定位ActionPopup::exec→QEventLoop等待。

本端曾只给测试加“可见且进入嵌套Qt事件循环”门禁，定点0.464秒/3 passed；但完整套件仍在该槽超时，证明该门禁不足以解释整套问题。候选已完整撤回，不修改产品或弱化原断言；补丁和原失败日志留`popup-guard-candidate.patch`、`markdown-final.log`，不把定点通过报成完整Markdown通过。具体Cocoa事件时序根因本轮尚未证实，作为明确验证边界保留，不修改共享Panel来规避。

## 最终本端结果与正常构建

- 恢复全部测试原文后，显式选择Markdown另外28函数（含数据行）共36/0/0，详见`markdown-selected-functions.json`和`markdown-related.log`；保页/选区/宽度/批处理/控件位置均通过。它明确排除了上面仍超时的外部点击槽，不写成完整37/0。
- 真实MainWindow三槽（鼠标切换、会话列表splitter、共享捕获控制跨会话）含init/cleanup5/0/0；鼠标重返89.034ms/处理事件至93.586ms。已查看自有正常窗口截图，未读取用户历史或替换用户App。
- 原产品同源定点富历史5会话+32行CJK5会话，QtTest含init/cleanup4/0。已查看CJK首批、全页补齐、warm返回和MainWindow共4张关键图。证据模式32行CJKcold116.353ms/repaint127.537ms，warm82.975/86.767ms；complete605.134ms包含首屏PNG写入，不与无PNG样本的547.607ms混用。首批/补齐后当前视口保持一致，不能只据这几张图宣称历史条数完整，完整性另由原断言检验。
- 产品提交仍`1d4e1addbf7a489880f0d5553fdb29e818330840`；已ff消费Windows验收文档`125518c5c`，无产品差异，冻结的Panel/头/原测试/MarkdownView/MainWindow测试字节均精等。Mac未另提交产品或测试改动。
- 正常Release OFF/OFF `MaiChat.app`构建与独立profile `--smoke`返回0，PID44478，可执行文件182917064字节/SHA256 `d761ee7741819876b21b9420346046e420aeb3f501f6a19d5e7a83a1eb1afa29`。实际加载Qt6.12.0，正常bundle位置见`normal-artifact.json`，不称为客户现有安装程序或设备二进制读回。
- 已读取Windows附件和125记录：229/37/3及其ZIP验包属于Windows实际结果，未复用成Mac37通过。本端没有再做128行淘汰负控制，也未复测客户录屏场景；现场版本仍沿用原待核边界。

本批Mac消费与独立结果已记录，保留上述Markdown阻塞项，整体不标“所有平台全套通过”。首轮Panel模态停顿、Markdown超时、候选门禁不足均保留，不因后续分组功能验证通过而清除。保留本地正常构建、小证据与任务专属profile日志，不涉及其他任务缓存或公开资产。
