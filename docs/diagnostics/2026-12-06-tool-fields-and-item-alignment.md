# 工具详情三段、单次摘要与 item 对齐审计

## 用户要求与本批行为

移动端/桌面端的普通 IM 与创作中心都按“参数、工作目录、输出”阅读；错误单列。单次执行也先显示计数摘要，展开后显示工具名/状态卡片，再打开详情。完整命令只在参数区出现一次，未提供的目录不以本机或当前会话路径填造。参数指定目录与实际回执报告目录有区别，界面明确标识请求值。

本批只修改宿主显示投影，不改执行核心、持久原文或工具 v1 事件。普通 IM 保留完整规范卡；创作中心完整参数 JSON 才拆出命令/目录，其它参数继续保留；损坏、尾部有错误文本、分页未完整读取时原文保持可见，不把片段当完整对象。原输出、错误、分页、选择、引用和展开状态仍各自保留。

## 三种 item/part 不能混称

| 层次 | 本仓库实际对象 | 职责与边界 |
|---|---|---|
| 模型供应商响应 | MaiModelOutputItem / MaiModelTextItem | 前者保存完整原始响应对象及不透明身份，后者定位可见发言；用于供应商续接/运行事实。存在 item，但不是命令执行卡片的数据模型。 |
| MaiAgent 领域与创作中心 | MaiMessagePart 内的 MaiToolPart | 持久保存工具名、callId、input、output、error、state、可选 execution，以及 modelOutputVersion。普通宿主卡片基于这些片段；没有直接使用 Codex 命令执行类型。 |
| Codex 到普通 IM 的记录 | Codex ThreadItemPayload → 工具事件 v1 → MaiRemoteToolEvents | 远端 Codex 执行事件；接收端是被动归并/显示，不在 MaiChat 重新执行这些命令。 |

因此：普通 IM 的常规工具 payload 字段源自 Codex 定义；MaiAgent 创作中心与 Codex 的领域结构**并未逐字段等同**。共用卡片视觉不能作为结构已完全对齐的证据。供应商响应 item 与 Agent 执行 item 也不是同一层。

## 参数、目录、输出怎么取得

| 显示内容 | Codex/普通 IM 原字段 | MaiAgent/创作中心原字段 |
|---|---|---|
| 参数 | command；其它工具按 arguments、changes、query 等实际字段显示 | MaiToolPart.input 原 JSON；仅已知命令工具的完整 cmd 对象拆字段，剩余参数不丢弃 |
| 工作目录 | item.cwd | shell 完整回执中的 initial_working_directory 优先；否则仅能展示 input.workdir 请求值。两者都无值时显示未提供 |
| 输出 | Core 归并 output，来源由工具类型决定 | MaiToolPart.output，原生命令回执中的 stdout 只解码一次，恢复标识等其它事实仍保留 |
| 失败与耗时 | error、durationMs、exitCode（有值且类型合法才展示） | 原 error 与已保留回执；不能把缺值解释成0或成功 |

没有从终端画面/普通聊天正文猜命令，没有根据 cwd/path 重新读文件，没有重执行历史工具来补数据。相对 workdir 请求值不冒充已执行的绝对目录。

## 透传与显示缺口

普通 IM 静态链：Codex serde payload → AicliToolEvent → 分片 SDK 自定义消息 → C++ Core → Qt 原 JSON / iOS canonicalJSON / Android JNI+SQLite。对正常大小、合法完整事件，发送/接收均保留整个 item，未知字段也留在原记录。

| 字段/能力 | 当前实际情况 |
|---|---|
| 命令、参数、目录、输出、错误、耗时、退出码 | 源事件已有；此前移动端部分只投影命令和输出，本批补齐可用显示字段。 |
| processId、source、commandActions、namespace、pluginId、scriptPath 等 | 正常 payload 中仍保留；UI未全部展示，不等于传输时丢失。不能把远端进程/路径当成本机操作授权。 |
| 大 item 的完整详情 | **真实能力缺口**：发送前快照超过256KiB时只发白名单摘要；该路径中单值编码大于8KiB也不保留，标记truncated与originalBytes。大 arguments/changes/commandActions/command 等可能缺失。当前无补取入口。 |
| 权威开始/完成时间 | **真实透传缺口**：上游 ThreadItem 外层及通知有可空时间，但现桥只送 payload，未保留该层时间。MaiChat接收时刻不是执行时刻，不能用耗时反算。 |
| Creator execution / modelOutputVersion | MaiAgent持久层保留；当前移动快照工具投影未包含这些字段，远端详情入口目前仅input/output/error。execution参与详情版本，不代表其事实已展示。modelOutputVersion属于模型上下文语义，不应简单变成UI状态。 |
| Creator完整详情 | 既有只读get_tool_detail按message/part/field/revision分页；与Codex源session/thread/turn/item桥不是同一个身份协议，不能混用或宣称已经支持IM大item补读。 |

## 与 Codex 的逐项关系

参考本机固定上游提交 `af71942309704997f4bdc86c020717646423c080`（2026-11-26），不冒称跟随最新main；发送端实际Codex提交为 `0d9fd1cd1684d28f470769552113c23a4bb377f8`，父仓 `b41f5c4cff8ab961cc8857fb245987f3fa8201db`。

- Codex 对命令执行有独立类型，定义命令、目录、进程/动作来源、累计输出、状态、退出码与耗时。MaiToolPart是通用工具调用，参数及结果主要在JSON原文内，不能只靠改名变成同一结构。
- Codex的执行状态与MaiToolState并非一一等同；后者还承担授权等待和取消等宿主状态。UI应呈现实际来源，不能把未知或拒绝归成成功。
- MaiAgent的execution还保存开始/副作用/超时/取消/恢复建议等独立事实；当前部分事实不进入卡片DTO。是否新增统一领域执行item应另按这些生命周期及旧数据兼容设计，本批没有重写持久模型。
- 上游命令原定义与当前固定基线可核：[Codex ThreadItem 定义](https://github.com/openai/codex/blob/af71942309704997f4bdc86c020717646423c080/codex-rs/app-server-protocol/src/protocol/v2/item.rs)。

## 发送端协查结果与协议边界

按用户授权联系mac-multi-ai-code，只读协查确认：v1仅推开始、输出增量、完成；无按字段字节分页的完整缓存/补读命令。上游实验历史读取也不是本桥的按字段分页，历史本身还可能已被上游截断。

其提出的后续能力方案是：在裁剪前捕获有界详情，能力协商后独立只读request/result，绑定认证owner与完整调用身份、字段、不可变revision、UTF-8字节偏移及完整性原因；不在旧v1塞新kind，不用重新执行/读路径恢复历史。该方案**仅协查提案，未冻结、未实现**；本批不声称大详情已可补读，也未新增第三方库或产品接入。

## 验证与证据

证据目录 `.cache/ios-tool-fields-20261205/`。初始Mac构建只因错误目标名退出，改用已有target继续，原日志保留。iOS首轮结构化参数断言发现JSON显示带无谓的斜杠转义，使用标准序列化选项修正后原用例通过；JSON原对象和持久内容未改。Qt原回归对完整参数JSON的断言已按新显示契约更新，同时检查命令只一次、其它参数完整、原始数据不改。

iOS模型/持久化148/0；界面首轮4槽中3通过，结构化参数定点修复后1/0，长命令、单次摘要、分页/追加、Creator仍有对应实图。Mac原生IM新单卡/三段及旧卡/分组/引用9/0，远端Creator47/0、本机Creator27/0，正常OFF/OFF App构建与启动smoke通过。已查看真实自有截图与录屏抽帧，不触发付费模型或使用真实用户聊天作测试。

公开5.0.5既有tag与资产不变；正常iOS243构建/安装和Windows同源复核结果另据实补记，不以Android已装298替代本端结果。

## 最终交付补记

Qt产品提交`752448fa77f89e643fdd7af2dea2f506abd5d44e`，iOS产品/审计提交`ad91efda32a71e0c9573b0e3a44f1666c310b15c`。正常iOS4.0.4(243)已从242保留数据覆盖安装成功，设备版本读回正确；无测试参数启动，PID18032在两次采样一致，运行路径与安装bundle匹配。安装源严格验签与设备profile核对通过，executable SHA256 `ddcec81eba283ccdc265ffdb94d4ba711b47edc6126e56310bb95a1e6cc917ce`；不称其为设备二进制读回哈希。回执在上述目录`artifact.json`、`installed-proof.json`及原安装/启动/进程JSON中。

Mac正常本地App executable SHA256 `89934e873f2e621dea66744b6d003028b8a54785cee674c2b57de62d955b7ed7`，OFF/OFF构建与smoke0；本机组件9+47+27通过。没有关闭或替换用户正在运行的`/Applications/MaiChat.app`，其运行中版本不等于新本地构建。

Android对应端提交10803f09873d07195a54261c180704f568f51421，正常298已保数据安装并启动，其本端JVM69/0、原生4/0，13图已看；回执873ec095。Windows按同一Qt源做本端9+47+39=95通过（字体数据行数不同），正常包构建、staging/ZIP及裸PATH smoke通过，验收补记81318ff7。Mac侧已读取这两份真实回执，不把它们写成本机执行结果。桌面既有公开5.0.5与用户正在运行的应用均不改。

本批界面三段/单次摘要与审计已交付；大item详情只读补取仍是未冻结提案，权威执行时间仍未进入既有IM桥，不声称已经实现。未做真实双账号云端投递或供应商付费任务验收。

清理仅涉及本任务临时的上游源码提取副本与联系人查询副本，原始日志、已看截图/录屏、签名243 App和Mac正常构建保留。任务自有模拟器已关闭，作为同类回归环境保留；既有构建目录、14.4运行库和其它任务WIP均未删除。
