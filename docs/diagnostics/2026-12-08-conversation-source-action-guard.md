# 保留消息页的动作与异步复制守卫

2026-12-08，macOS arm64 / Qt6.12.0，继低层实体展示库检查点。复现操作：保持同一消息 QWidget 存活，模拟其源 account/session/page 代际改变，再触发旧动作；或阻塞复制 worker，先发起复制、切换源，再交付后台结果。预期旧源动作不执行，旧结果不能覆盖剪贴板；切回同一有效源时允许正常操作。销毁控件不是此用例的替代。

## RED与修正

旧接口只检查QPointer。相同自有控件控制实际得到2 pass/3 fail：retained owner 的回复动作仍计数，图片和文件旧结果均把 sentinel 剪贴板改为文件URL。测试不 show、不抓取桌面；文件来自 QTemporaryDir，offscreen 剪贴板仅属于本测试进程。

新增 Actions.isCurrent 和菜单 Callbacks.isCurrent，业务动作必须有宿主提供的只读、GUI线程、权威代际谓词。缺谓词即不执行；不能以QWidget仍存活代替源有效。所有菜单、原始数据复制、正文交互/选区复制、代码复制按钮、引用延迟回调和宿主动作均重核。图片/文件复制在安排I/O前核验，完成后、发布剪贴板或错误反馈前再核验；谓词不在worker运行。

MarkdownLabel 保留可独立使用的无业务源模式；共用消息行始终安装该守卫。原生代码复制按钮也接受同一谓词，防止通过其独立回调绕过消息菜单。

普通 IM 适配捕获消息页 render generation、联系人和账户身份；完整重建/账户变化使旧动作失效。没有把网络 reconnect/request generation当作消息页身份，避免同一账户正常重连后未重建的合法历史行永远失去交互。Creator/Remote须注入其自身实际 owner/account/turn/page代际，不伪造字段。

## 验证与边界

独立低层消息行测试最终21/0，包含原18个内容/动作控制及retained-source动作、两种异步复制；补查旧原文动作、已选文字和代码复制，以及无效源在I/O前即拒绝。正常maichat、MainWindow、Creator retry测试目标编译/链接成功。GUI目标未运行，不能称原生交互验收。source-guard-red/green与build日志位于 `.cache/shared-message-layers-20261208/`。

本提交只收口“控件仍活着但数据源已经改变”边界。流式更新横偏/选区保持、通用typed工具字段分页与普通quote/permission目标接口仍由组件owner后续实现。789的同widget identity结果没有被扩大为这些能力均已实现。a985包、运行App与公开5.0.6资产未动。
