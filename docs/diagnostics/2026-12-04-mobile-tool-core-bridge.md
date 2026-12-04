# 移动普通 IM 工具帧共享核心入口

用户明确要求 iOS/Android 接入普通 IM 跨消息工具汇总。两端继续调用现有 MaiRemoteToolEvents 的协议校验、分片归并、顺序与终态保护，不在 Swift/Java 重新拼装协议，也不调用 Agent/模型。

SessionIM 增加进程内薄 C ABI：Create/Destroy/Request/Free，仅转换字符串、状态与所有权。malloc响应由专用Free释放，异常转换invalid，句柄由宿主串行访问。Android可继续直接class JNI，核心只有一套。

Core增加按scope导出/恢复尚未完成的本地分片快照，用于宿主SQLite重启恢复。保留原started时间、按可信now检查TTL，完整集合/损坏/冲突/超预算拒绝；恢复复用同一processFrame验证，失败不改变原状态，不创建新卡，不改变cards/seen或其他scope。不是新的网络协议，原processFrame/restoreCard行为不改。

复用 `.cache/remote-tool-core-20261202` 构建，原路由、原工具事件及新增C ABI三套CTest全部通过（3/3）。新增7组覆盖跨UTF8分片重启、逆序/重复/终态、scope错误、TTL、冲突/partCount、预算与全状态原子性；C头按C语言语法检查及diff检查通过。主端复跑记录 `.cache/mobile-im-tools-20261204/core-tests.log`。

此最小提交仅共享核心入口，不代表移动端SDK、持久化、UI或真机已完成。后续iOS/Android按各自实际验收记录；本轮不改已发布5.0.5资产。
