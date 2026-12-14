# Windows 5.0.12 原生错误类型对照

2026-12-14，Windows x64，公开版本 5.0.12 的打包目录，提交 `20c4ba372`，CodexAgent `4a7639fb6`。实测 DLL SHA-256 为 `af182bb3281dd08806873797687ed21250c38777dfce39a9f6174f6a94c3cda5`。只使用本机回环服务器、临时工作区、合成输入和测试凭据。没有读取真实账号、聊天、生产请求或错误正文。

通过 ABI 3 的 routed 接口启动 GPT-6.1 Sol，回读操作权限 ask，选择并回读 max。连续两次合成输入均到达 Responses，核对模型、强度、凭据归属、流标志和 store=false。两轮完成。以下各行使用独立测试引擎，检查 error 和 task_complete.error 中的结构化信息。

| 回环控制 | 返回分类 | 结构化状态码 |
| --- | --- | --- |
| HTTP 400，unsupported_value，参数为 reasoning.effort | other | 无 |
| HTTP 401、403、404、422，提供测试凭据 | http_connection_failed | 各自保留 |
| 流内 response.failed，invalid_request_error | other | 无 |
| 宿主凭据回调不可用，回环服务拒绝无授权请求 | other | 无 |

普通 400 经 codex-api/src/api_bridge.rs 转为 InvalidRequest，在 protocol/src/error.rs 归入 Other。合成 400 中的机器字段仍出现在错误消息内，不能直接显示或记录整段内容。缺凭据负控还观察到无 Authorization 的回环请求，不能由 other 单独推断用户网络、额度、强度或凭据状态。已同步给负责共用错误映射的一端。测试脚本与脱敏分类结果在本机 .cache/release-5.0.12-20261214。

同版 Mac 公开下载另从 Windows 端分段按序读取全部 301,890,585 字节，SHA-256 为 `ad1115c44122a3e1b028839411afc823678d99fc9c4c1d405f71a9c73086dcea`，与原件、GitHub 和公开校验表一致。发布页已补齐双平台说明，七件 ID、大小、状态、摘要与原标签均未改变。
