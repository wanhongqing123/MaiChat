# 远端 IM 工具卡片 v1

本协议把 Multi-AI Code 已有的 Codex 工具 IPC 事件送到 MaiChat。当前展示接入
Mac Desktop；解析和归并在不依赖 Qt 的 `SessionIM/MaiRemoteToolEvents` 中，后续
移动端可以复用同一份核心。它只显示远端已有调用，不执行命令、不接入 MCP，
也不把卡片当成新的用户输入或上下文自动交给 Agent。

## 用户操作

在 IM 联系人会话接收工具消息，默认看到“正在运行/已运行/运行失败 + 命令摘要”。
点击箭头一次展开参数、工作目录、输出及退出码/耗时。增量在原卡片更新，用户的
展开状态和仍存在的文本选择保持；内容较长时显示更多。切换会话再回来仍使用同一
消息身份。失败、未知终态和明确截断不会显示成成功。缺失的错误区段不占空白。

## 腾讯自定义消息

使用持久化 C2C custom 消息，不是 `onlineUserOnly` 活动信号。工具分片设置
`messageControlInfo.excludedFromUnreadCount/excludedFromLastMessage`，避免每一片
变成服务端未读/最后消息；应用只对首张实时卡片计本地未读一次。payload.description
为空，不给每个分片生成离线推送。普通文本和审批保持原发送方式。

[官方 Web SDK 文档](https://www.tencentcloud.com/document/product/1047/47993) 说明上述
消息控制选项以及 12 KB 包体限制。本实现把 custom data 限在 8192 UTF-8 字节，
为 SDK 包装和 machine 来源元数据预留空间。

```json
{
  "namespace": "multi-ai-code-tool",
  "version": 1,
  "transferId": "codex-im-3:unique-transfer-nonce",
  "sourceSessionId": "source-session",
  "partIndex": 0,
  "partCount": 1,
  "data": "BASE64_OF_RAW_UTF8_BYTES"
}
```

每片原始字节最多 5120，总事件最多 512 KiB/128 片。字节片可以拆开 UTF-8 字符，
但在解码为文本前必须拼齐。身份非空白且最多 256 UTF-8 字节，Base64 必须是标准
canonical 编码，JSON 结构最多 64 层。分片组按 owner/SDK、peer、source session、
transfer 隔离；重复一致片不重复追加，冲突或越界片拒绝。

重组内容是原 `AicliToolEvent`：`tool_started/tool_output_delta/tool_completed`，
携带 thread/turn/item、sequence、reply/task、toolType 和原 Codex item 字段。
支持 commandExecution、fileChange、mcpToolCall、dynamicToolCall、webSearch、
imageGeneration、collabAgentToolCall、imageView、sleep 的只读显示。

## 路由和归并

发送端只能匹配已绑定的 session + task + reply，没有 sole-route 回退。账号代际、
当前 SDK/runtime、peer 权限、自动回复开关和本地接管均参与授权；每片发送及凭据
刷新后再次核验。独立发送队列不占普通回复或审批队列。

接收端不要求绑定本地 Agent Session。稳定卡片 key 包含本地 owner/SDK scope、
peer、source session、thread、turn、item；连接 generation 只过滤异步迟到，
不写进历史身份。同调用 sequence 水位和终态屏障拒绝旧增量/重复终态；完成快照
可以独立建卡，并以其上游捕获结果为准。`completed` 表示调用已结束，是否成功
另外看 phase/failed/status/exitCode，未知状态不猜成功。

Core 的在途预算默认 64 组/4 MiB/120 秒；显示窗口最多 4096 卡/32 MiB，容量紧张时
先淘汰最旧已结束缓存，运行中窗口不被挤掉。数据库保存完整历史。重启恢复在查询
阶段就按真实 UTF-8 字节限制到 32 MiB，不先全量构造 QString。数据层还有 sequence
和终态防回滚，避免缓存轮换后旧漫游覆写已完成卡片。

分片单独存 `tool_event_frames`，卡片通过 `tool_card_json/tool_card_scope` 显式
upsert，普通消息仍按原逻辑去重/分页。Raw 帧和工具卡从 Agent admission、普通
搜索及 IM 上下文导入排除。当前连接的恢复/入站错误即使触发 disconnect、同账号
重连或对象析构，也不能继续旧批次或发送旧 ready 通知。

SDK 漫游先读原有 20 条窗口；发现工具 transfer 缺片才按原始最老 SDK Message
继续补拉，最多 8 页/4 MiB，并检测重复 anchor。SDK/owner/profile 改变立即停止
旧回调。这样一份超过20片的终态可在预算内恢复，不改成无界全量历史同步。

## 限制

队列/网络失败可能丢弃更新，不承诺无限缓存或完成必达。未拼齐的 transfer 不作为
成功卡片展示；已显示的 running 只表示最近收到的状态。序号缺口及 bridge/输出
截断会标记详情不完整。完成快照本身也可能经过上游捕获限制。

这次没有移动端 UI、真实 SDK 双账号云端收发、旧 macOS/Windows 实机、模型或
付费请求的验收声明；实际执行范围见对应诊断记录。安装中的应用不被测试替换。
