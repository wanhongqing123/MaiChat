# Qt 命令详情与单次执行摘要统一

用户要求：普通IM、远端Creator与本机Creator按参数/工作目录/输出阅读；单次工具默认计数摘要，展开显示工具身份与状态，命令不重复作标题。错误仍独立保留。

本批修改MainWindow归组门槛为完整身份>=1；RemoteIMToolCardWidget仅以工具身份和状态作标题，详情独立cwd字段；AgentToolDetailRow保持原input/output/error分页协议，但完整JSON才拆出cmd/workdir，并共用显示投影；本机Creator按同三段显示，仍解码一次stdout并保留恢复元数据。请求目录和回执报告目录不混称；参数不完整/异常时保持原文，不推测执行目录。外层已经显示状态的IM详情头只补耗时/退出码，避免重复身份行。

证据：`.cache/ios-tool-fields-20261205/`。macOS27.2 arm64，自有QPA Cocoa窗口，生产组件与正常OFF/OFF构建，不读取用户聊天或调用付费模型。

- mac-im-final.log：单次三段、旧卡增量、展开保留、分组边界、跨页和引用9/0。
- mac-remote-detail-final.log：远端Creator分页、身份/版本、选择、缩放箭头及命令详情47/0。
- mac-creator-final.log：本机Creator分组、箭头、懒加载和5种命令回执27/0。
- mac-build-r5.log成功，maichat正常构建；mac-smoke.log退出0。正常App版本仍5.0.5，MAICHAT_LOCAL_PREVIEW/MAICHAT_USE_FAKE_CLIENT均OFF，仅验证新本地App启动，未替换正在使用的旧App或发布资产。
- 新旧自有截图已查看。首次构建错误target名、首轮远端用例仍期待旧输入JSON的失败日志均保留。断言更新后继续检查命令仅一次、tty/yield等其它参数完整和原输出不变；没有用UI投影覆盖持久原文。

Windows消费本提交由其本端再验，不用Mac结果代替。item源裁剪、权威时间和Creator领域模型差异见同批item审计报告；本批没有新增传输协议或重写MaiAgent。
