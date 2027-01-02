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

## 先产生事件，再分发

同一来源先产生带稳定身份的业务事件。本地订阅者负责界面，远端订阅者只取允许发布的部分，二者独立维持订阅代次、请求回执和生命周期。不要从已经渲染的文字反推工具，也不要为远端再执行一次请求。

- 外部连接器以 MaiConversationSession 向观察端发放端口。内嵌 CodexAgent 在 DesktopCodexFrame 内为一次原生事件共享解析和投影，界面、归档和同步消费同一投影，保留各自的上下文。
- 自研 MaiAgent 通过 DesktopMaiAgentConversationSource 使用原核心的串行工作线程。普通提交一次返回用户消息 ID 和轮次 ID。首条用户消息的 turnId 与本轮首个助手消息 ID 相同，消息 ID 保持独立。未参与提交的观察端也能在首次输出前显示运行状态。暂停观察不停止运行，工具详情沿当前版本的游标分页读取。桌面创作中心默认使用 CodexAgent，自研端测试直接装配同一个 ConversationSourceView。移动端使用原生界面和同一个 C++ 工具状态投影。
- MaiStudio 将公开步骤交给 Mailbox.publish，发件箱不再接收原始工具回调。定制 Codex 的 Multi-AI Code 保留内部事件，在业务输出处投影再交给 IM。

## 远端事件协议 mai.conversation v1

一个远端事件由 **conversation 事件头和一份内容** 组成。事件头定义业务身份与语义，正文、结构化片段、工具详情和附件只占用一个通道内容位置。新后端先实现命令与事件，再复用已有传输绑定。传输层的路由、消息 ID、登录代次与投递确认独立维护。事件头不能用于选择收件人、创建可执行的审批请求或代替账号授权。

示例为一个已拒绝的工具步骤。所有通道都使用以下事件头。

```json
{"ns":"mai.conversation","v":1,"kind":"tool","sessionId":"room","turnId":"turn","id":"step","state":"declined"}
```

| 字段 | 含义 |
| --- | --- |
| ns、v | 固定为 mai.conversation 和 1，独立于 IM 信封和引擎版本 |
| kind | input、message、tool、tool.delta、activity、receipt、result、error、approval、question、interrupt、attachment、remove。各来源只发送实际支持的类型 |
| sessionId、turnId、id | 会话、所属轮次和逻辑项。没有真实轮次时允许空 turnId。工作站用原 input.id 标记本次交互。不得把 TIM 分片 ID 用作工具身份 |
| state | 工具使用下文的状态。活动使用 running、thinking、waiting、tool 或 idle。停止活动不等于执行成功，只有来源的明确结果才结束业务轮次 |
| seq | 可选的来源序号。工作站按步骤排序，活动租约按活动序号更新。原始工具输出的分片序列只在该工具内比较 |
| fragment | 可选的 index 和 count，均从 1 计数，同一逻辑项各片沿用同一 id。字节传输层可有独立的重组索引 |

| 传输绑定 | 事件头与内容 |
| --- | --- |
| 同账号 Session Sync | 房间行的 conversation 与 parts 同行，房间活动与 outcome 分开。服务在输入、控制、回执出队时用原始请求生成事件头，命令参数仍走原操作校验。活动、审批和问题由房间投影提供。独立会话绑定在进入 SDK 前序列化这些值 |
| MaiStudio | maistudio.session 的 conversation 与 text 同帧，progress 正文采用下文的公开快照。结果、回执、状态与独立附件沿用工作站业务语义。由已选通道投递，同一消息只发一次 |
| Multi-AI Code | 定制 Codex 公开文字的 conversation 放在 TIM 云端元数据，正文留在原生 TextElem。工具在重组后的事件中携带 conversation，原始详情与增量按专用通道处理。临时活动随原有到期时间发送 |

这三种绑定对正文和控制参数的物理封装仍不同。普通人际聊天、设备目录、文件字节、服务登录和审批执行协议不由此事件头替换。不能用应用层 seq 在不同通道之间构造全局排序。

[C++ 事件头](MaiRemoteEvent.h) · [同账号绑定](../SessionIM/MaiSessionEvents.h) · [MaiStudio 类型](https://github.com/wanhongqing123/multi-ai-code/blob/850e1df3ae1f57a85e8811e8e05b9130bc5d631c/electron/conversation/remote.ts) · [Multi-AI Code 类型](https://github.com/wanhongqing123/multi-ai-code/blob/256425dbc481e2a4d5ab7e003319c1335589ef60/electron/conversation/remote.ts)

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

正文片段 kind 为 text，包含 text。工具片段 kind 为 tool，包含 tool、state 和可选的 durationMs、exitCode。工作站单文件摘要另见 FC1。state 使用 pending、running、completed、error、declined、canceled、unknown。时长为有限非负数，退出码为有符号 32 位整数。缺失的时长和退出码不能补零。image、audio、video、file 使用 remotePartId 和可选 durationMs。附件引用由宿主按当前授权解析，不能拿来直接打开文件或访问网络。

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

### FC1 工作站单文件变更

沿用 `maistudio.session` v1 的 progress 与 `messageVersion: 1`。一个已结束的助手步骤只对应一个文件，消息和片段共用 64 位小写十六进制 ID。同轮多文件分别分配稳定的 ID 和 seq。无 file 的旧工具按原规则读取。

```json
{"messageVersion":1,"sessionId":"owned","turnId":"input-1","id":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa","role":"assistant","seq":3,"created":0,"completed":0,"active":false,"parts":[{"kind":"tool","tool":"fileChange","id":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa","created":0,"state":"completed","file":{"path":"App/Login.swift","action":"update","additions":3,"deletions":1,"oldPath":"App/Old.swift"}}]}
```

- 按动作区分变更和发送。只有 AI 实际产生的 `kind: tool`、`tool: fileChange` 且携带合法 file 摘要的步骤生成 FC1 卡片。普通发送继续走附件通道，包括 AI 直接发送仓库已有文件、修改后发送同名文件和旧 HTML 报告。发送者、文件名、扩展名和说明文字都不参与判定。修改和随后发送是两条独立记录，不能按路径或文件名合并。
- file 只含 path、action、additions、deletions 和可选 oldPath。路径用项目相对路径与正斜杠，不接受绝对路径、盘符、控制字符、空路径段、单点或双点路径段。文件名取 path 的最后一段。计数为非负安全整数。操作为 add、update、delete 或 rename。只有 completed 表示成功，拒绝、取消、失败及未知状态单独显示。
- 手机发起的步骤绑定原输入。桌面发起的文件步骤沿用 `desktop-<uuid>`，仅允许同账号原授权内已发布的文件读取详情。历史行 kind 为 tool，text 为公开步骤 JSON。条目由 device、grant、session、turn、item 精确关联。工作站预存详情。当前授权有效时，普通历史、批量历史和近期预览中的 FC1 行携带已归档的 detail。实时 progress 保持摘要格式。iOS 与 Qt 在收到缺少正文的最新成功步骤时提前读取，展开时复用已有快照或同一查询。所有路径仅用于展示，禁止据此打开磁盘、执行命令或恢复工程。
- 详情沿用 detail 查询和 detail-reply。文件的 detail 只有 content 字符串和 truncated 布尔值，不能混入 command 或 output。查询成功响应与历史 extra.detail 均带 ok 为 true、上述五个标识和这两个字段。缺失时保留摘要并允许重试。add 为原文，delete 为旧原文，update 和 rename 使用 unified diff，改名同时展示新旧路径。
- `mai_studio_merge` 生成 toolCard.item.file。沿用 `mai_studio_command_card` 验证并填入 item.content 和 item.truncated，保留公开摘要、状态及身份。折叠状态按消息独立管理。旧 `remote-im-diff-*.html` 作为普通附件展示，继续验证已有完整性信息。

## 各端如何接入

| 来源 | 产生统一消息的位置 | 专有信息的归属 |
| --- | --- | --- |
| 官方 Codex 连接器 | HostCodexSource 读取 item 与 turn，使用 MaiConversationStep | 原生 RPC、shell 详情和审批句柄留在来源 |
| CodexAgent | MaiCodexConversationProjection 处理进程内事件、快照和历史 | 运行时持有工具详情及原生请求 ID |
| 自研 MaiAgent | MaiAgentConversationProjection 使用已提交正文与执行事实 | permissionDeclined 只由明确拒绝写入，老记录不猜测 |
| Multi-AI Code | electron/conversation/steps.ts 处理定制 Codex 的公开文本及工具终态 | 普通 IM 发净化后的文本，工具专用通道保留已有结构化详情和独立序号 |
| MaiStudio | 同一 TypeScript 定义产生展示步骤，工作站发件箱持久化并重试 | 只给发起输入的已授权目标发送公开摘要 |
| MaiChat | SessionIM/MaiStudioConversation 与 Android 收件箱核对会话及输入，再按序展示 | MaiIM 只处理寻址和传输，原 maiim_studio_commentary 接口移除 |

新来源只应发布确认可见的步骤。不要把来源的完整内部事件直接转发到其他通道。

## 独立验收

在仓库根目录可直接编译测试，无需 Qt、Codex 可执行程序、MaiIM 或账号。

```sh
mkdir -p .cache/conversation
c++ -std=c++17 -IMaiChat/Conversation MaiChat/Conversation/MaiConversationWire.cpp \
  MaiChat/Conversation/tests/MaiConversationWireTests.cpp -o .cache/conversation/wire
.cache/conversation/wire MaiChat/Conversation/tests/fixtures/conversation-v1.json
```
