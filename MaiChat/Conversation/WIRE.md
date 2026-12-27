# MaiChat 会话展示协议 v1

## 边界

Agent 适配器负责翻译原生事件。会话层维护消息、轮次与可用操作。界面层只消费统一消息和当前会话授予的操作。只有跨设备时，应用才把公开快照编码到相应传输通道。MaiIM 负责寻址、收发、重试和投递确认。SDK 不需要理解 Codex 的事件名、工具或任务状态。

```text
IM / Multi-AI Code / MaiStudio / Codex 连接器 / CodexAgent / MaiAgent
                    ↓ 各自的来源适配器
          MaiConversationMessage + 有序 parts
             ├─ 本地会话事件 → 消息行
             └─ 公开快照 → 通道适配器 → MaiIM
                                      ↓
                         对端核对授权与归属后还原消息行
```

原生事件、公开展示消息和实时命令分开。原生 Codex 的 item 完成只确定一个步骤。turn 完成才结束本轮。IM 投递成功、已读、已受理、轮次结果分别更新自己的状态。收到文本、历史记录、工具摘要或导入会话时，不得据此创建审批句柄、启动工具或恢复写权限。

## 数据

[本地值类型](MaiConversationMessage.h)和[命令与事件](MaiConversationProtocol.h)不依赖 SDK。
[公开快照编解码器](MaiConversationWire.h)提供 `MaiConversation::EncodeConversation` 和 `DecodeConversation`。
外部连接器可直接参考 [TypeScript 声明](MaiConversationWire.d.ts)与[跨语言测试向量](tests/fixtures/conversation-v1.json)。类型声明只做静态检查。接收端仍须验证实际输入。

| 字段 | 规则 |
| --- | --- |
| messageVersion | 整数 1，独立于原生 Agent 版本和 IM 信封版本 |
| sessionId | 必填，必须与接收方从已授权路由得到的会话一致 |
| turnId | 属于哪个任务。没有轮次的普通 IM 用空串。不可按相邻消息猜测 |
| id | 来源稳定消息标识。传输重试、分片和进程恢复都要保持 |
| seq | 可选，从 1 开始的轮内展示序号，按步骤首次创建的次序分配。网络投递序号单独维护 |
| role | user、assistant 或 system。方向、发送者、收件人和送达状态来自本地可信上下文 |
| created、completed | Unix 毫秒，0 表示未知。时间只供展示 |
| active | 消息尚在更新。为 true 时 completed 必须为 0。不能从该值推断整轮结果 |
| parts | 按来源顺序排列的 1 至 1024 个片段。每项都有消息内唯一的 id、kind 和 created |
| quote | 可选，只含 messageId 和不超过 8192 个 UTF-8 字节的 preview |

命令的公开类型统一为 commandExecution，来源在本地保留原工具名和详情读取键。declined 表示审批被拒绝，例如用户拒绝执行命令。canceled 表示取消或中断。error 表示失败，包括执行结束且退出码非零。审批拒绝和取消优先于附带的非零退出码。只凭状态未知、已投递或一轮空闲都不能推断执行成功。

正文片段 kind 为 text，包含 text。工具片段 kind 为 tool，包含 tool、state 和可选的 durationMs、exitCode。state 使用 pending、running、completed、error、declined、canceled、unknown。时长为有限非负数，退出码为有符号 32 位整数。缺失的时长和退出码不能补零。image、audio、video、file 使用 remotePartId 和可选 durationMs。附件引用由宿主按当前授权解析，不能拿来直接打开文件或访问网络。

只接收 UTF-8 JSON 对象。上限为 8 MiB，各载体可以更小。ID 和工具名由 1 至 256 个 ASCII 字母、数字或 `_ - . : @` 组成，排除单独的点与双点。不能转发 local-image- 开头的附件引用。序号和时间戳不得超过 9007199254740991。字符串不含 NUL。拒绝重复键、未知字段、未知枚举、跨会话快照和不支持的版本。编码前过滤模型草稿、思考内容、原始工具参数与输出、本机路径以及导入记录。公开正文由来源明确指定，编码器不能识别正文中用户自行写入的敏感内容。

## 顺序、回放与交互

1. 按账号、授权代次、来源、设备和会话隔离数据。再按 turnId、消息 id、片段 id 定位更新。旧登录的回调不得复用，新授权不能读取旧授权的待收分片。
2. 本地事件按绑定代次与事件序号投递。快照传输在外层使用通道已有的修订号、重放游标和确认机制。先去重和补齐，再向当前绑定发事件。相同修订的冲突数据不得覆盖已确认正文。
3. 快照按消息身份替换，保留首次展示位置。seq 缺省时沿用来源列表顺序。一个消息内按 parts 顺序展开。只折叠同一作用域、同一轮次、连续出现的工具。中间出现正文、媒体或引用时立即结束工具组。
4. Codex 连接器收到已完成的公开 commentary 或 partial_answer 时立即产生消息。单个 delta 不能单独建行。最终回答由来源在确认后公开，轮次收尾不能把所有步骤重新拼成一条。其他 Agent 可用自己的提交事件标识同一边界，无需实现 Codex 协议。
5. 发送、取消、历史、工具详情、审批和提问继续走 MaiConversationCommand。宿主复核实时权限、请求 ID、轮次和目标，回放值永远没有请求权限。

## 接入现有通道

- 普通 IM 使用 SDK 的原生消息类型。宿主把引用、配文位置、附件和已验证的 Multi-AI Code 工具卡映射为片段。普通聊天正文即便长得像 JSON 也只显示为文本。
- 同账号 Session Sync 的桌面发布器共用快照投影。当前外层保留既有行格式和按需读取机制。加入历史、工具详情索引、分片、问答或附件字段后，整行不能当作严格 v1 解析。显示字段来自同一快照，扩展信息由 Session Sync 自行处理。
- 工作站仍用 maistudio.session v1。已授权的 progress 帧可把下列单步快照编码为 text 字符串。sessionId 等于来源会话，turnId 等于 replyTo 指向的原 input.id。使用设备授权和会话确定对端，禁止按正文寻址。每步一个已完成的 assistant 文本或终态工具，id 等于唯一片段 id，seq 必填且最大 1000000。沿用工作站 ID 限制，最多 96 个字符。工具不得使用 final- 保留前缀。内层最多 8000 字节，外层最多 10000 字节。

```json
{"messageVersion":1,"sessionId":"owned","turnId":"input-1","id":"tool1","role":"assistant","seq":2,"created":0,"completed":0,"active":false,"parts":[{"id":"tool1","kind":"tool","tool":"commandExecution","state":"completed","created":0}]}
```

工作站适配器将公开工具摘要交给现有只读工具卡。工作站新消息只接受上述 v1 展示步骤。发送端与接收端一起升级，不协商旧版，不发送第二份正文。多片文本的快照增加 `"fragment":{"index":1,"count":2}`，从 1 起编号，最多 256 片，同一步的 id 和 seq 不变。单片不带 fragment。旧的 state=commentary 格式退出收发路径。每个输入最多缓存 512 步，片段和已完成内容一起落盘，完整步骤只计一次未读。已存的聊天记录不删除。

短 result、error、回执、审批通知、附件继续使用各自的工作站信封。它们有不同的业务语义。长答复以 final- 开头的稳定 ID 发送文本步骤，再由 end-final- 标记结束。收到结束标记后继续等待迟到正文。普通状态不渲染成正文。禁止把执行参数、命令原文、审批凭据或工具输出放入工作站公开步骤。

## 各端如何接入

| 来源 | 产生统一消息的位置 | 专有信息的归属 |
| --- | --- | --- |
| 官方 Codex 连接器 | HostCodexSource 读取 item 与 turn，使用 MaiConversationStep | 原生 RPC、shell 详情和审批句柄留在来源 |
| CodexAgent | MaiCodexConversationProjection 处理进程内事件、快照和历史 | 运行时持有工具详情及原生请求 ID |
| 自研 MaiAgent | MaiAgentConversationProjection 使用已提交正文与执行事实 | permissionDeclined 只由明确拒绝写入，老记录不猜测 |
| Multi-AI Code | electron/conversation/steps.ts 处理定制 Codex 的公开文本及工具终态 | 普通 IM 发净化后的文本，工具专用通道保留已有结构化详情和独立序号 |
| MaiStudio | 同一 TypeScript 定义产生展示步骤，工作站发件箱持久化并重试 | 只给发起输入的已授权目标发送公开摘要 |
| MaiChat | SessionIM/MaiStudioConversation 与 Android 收件箱核对会话及输入，再按序展示 | MaiIM 只处理寻址和传输，原 maiim_studio_commentary 接口移除 |

同一消息协议允许不同的载体。普通 IM、同账号 Session Sync 和工作站有各自的授权、分片及回执要求。不要把来源的完整内部事件直接转发到其他通道。

## 独立验收

在仓库根目录可直接编译测试，无需 Qt、Codex 可执行程序、MaiIM 或账号。

```sh
mkdir -p .cache/conversation
c++ -std=c++17 -IMaiChat/Conversation MaiChat/Conversation/MaiConversationWire.cpp \
  MaiChat/Conversation/tests/MaiConversationWireTests.cpp -o .cache/conversation/wire
.cache/conversation/wire MaiChat/Conversation/tests/fixtures/conversation-v1.json
```
