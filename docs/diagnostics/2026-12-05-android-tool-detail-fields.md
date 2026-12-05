# Android 工具详情三段与 item 字段审计

用户已明确要求移动端与桌面命令详情统一为参数、工作目录、输出；Android 在
`72671e58` 标题去重的基础上继续实现。Mac/iOS 及两个共享 Qt 文件由 Mac 端负责。

复现操作：普通 IM 收到含长 Python 脚本、cwd、结果的规范 commandExecution 卡片，
展开分组再展开单卡；Creator 展开携带 `{cmd, workdir}` 的 Shell 调用。
预期：标题只标识工具及状态；参数显示原命令一次；目录独立；输出独立。
目录未提供时不编造路径。命令、JSON、工具身份、持久化、分页协议均不改。

实施计划采用已有的需求梳理、先失败再修复和交付前验证流程：

1. JVM 先覆盖 IM 命令/目录分离及 Creator 完整与分页不完整参数的显示。
2. IM 呈现模型增加独立目录值，原生详情复用现有有界、延迟装载字段。
3. Creator 只在完整 Shell JSON 参数上拆分 cmd/workdir；保留其他参数及原始缓存。
   非 Shell、未完成分页和非 JSON 参数保持原文，错误/离线/重试和读取边界不变。
4. 审计 Core→JNI→持久化→UI 字段，区分保留但未展示与源头未提供；不新增协议。
5. 同源码正常与隔离构建，用长脚本走原生 reducer、SQLite、真实卡片与触摸，
   核对选区原文字节和原 JSON；查看实际图，核对普通包版本/摘要/签名/启动。

已知前置证据：标题修复 JVM 52/0；正常 4.0.4(297) 已保数据安装并启动。
297 隔离包首次在 Gradle 默认 2GiB heap 的 packageDebug 阶段出现
OutOfMemoryError/StackOverflowError，未安装、未取得真机通过结果；原日志保留。
累计字段包将提高本次命令的构建 heap、限制 worker，再按实际结果记录。

本轮不读取真实会话/剪贴板/位置，不触发付费模型请求，不改公开 5.0.5。
后续实测证据在取得后补记，不用其他平台结果替代 Android 验收。

按新增明确交互，完整五字段身份的单卡也默认收起为次数摘要，展开后才显示工具卡。
缺失身份的旧卡仍独立显示；已有次数与工具名文案、分组稳定身份、引用定位保留。

源码审计：普通 IM 的 `MaiRemoteToolEvents` 将收到的 item 整体存入 cardJson，
JNI 返回同一 JSON，AndroidChatHistoryStore 持久保存；UI 此前把 cwd 拼在参数内。
已保留但未单独展示的命令字段包括 processId、source、commandActions、pluginId、scriptPath；
协作 item 的 agentsStates/model/reasoningEffort 也不等于丢失持久数据。
本仓库不能证明外部发送端是否已裁剪，原 truncated/outputTruncated 提示继续保留。

Creator 不是直接映射 Codex ThreadItem：MaiToolPart 传 tool/input/output/error/state，
input 是原始参数 JSON；移动 exec_command 使用 cmd/workdir/max_output_tokens，
输出可能含 initial_working_directory。MaiToolPart.execution/modelOutputVersion 未进入
当前移动快照，不能从输出文字猜执行事实；本批审计记录边界，不擅改共享接口。

首次 RED 26 项有 15 项失败：IM 新分段 4、Creator 分段 6、单卡摘要行为 4、
另 1 项为新增测试误用快照对象同一性，已改为原 ID/JSON 等值；原日志保留。
实现后 10 类 JVM 共 67 项通过，失败/错误/跳过均为 0。构建版本为 4.0.4(298)。

独立审查发现 Android JSONObject 容忍完整对象后的非 JSON 尾部，可能在字段拆分时
隐去无效命令尾文；新增参数/结果两项用例实测 RED 后，使用工程既有 Gson 的严格
流读取器验证整个 JSON 文档再投影。非标准语法、尾文、未读全输入保持原文。
最终同 10 类 JVM 共 69/0，失败/错误/跳过均为 0。

继续核对项目现用 Gson 2.8 的 skipValue，发现仍容忍字符串内未转义控制符与反斜杠
单引号；补字符串语法校验，新的非法转义用例先 RED，再同 69 项全过。
原生仪器用例另外覆盖八项 Android 实际解析环境边界，待真机运行后记录结果。

最终 Android 实际验证（2026-12-05，PKD130 / Android 15 / arm64）：

- 产品冻结源 `10803f09873d07195a54261c180704f568f51421`，包含字段/单卡提交
  `52e51cfb614331665dd8350837438ebcbc660ce9` 和此前标题提交 `72671e58`。
- 正常 4.0.4(298)，debug、非隔离、非本地认证；APK 1692007837 字节，SHA-256
  `46b6c260c3aec9717911cd18ed8867f3a20c9f5c515a09f9bbbf54d0e83e4562`。
  从 297 保留数据覆盖安装；设备 base.apk、版本与签名核齐，冷启动 PID 17100
  在 3 秒与后续 5 秒两次采样稳定，没有该进程启动 fatal。
- 同源隔离 APK 与正常包的 Android 产品文件原始摘要精等，两 ABI 的
  libmaichat_agent.so 逐字节精等；六份正式 Skill 均内嵌在正常包两个 ABI。
  暂停的 builtin-files 工作区草稿未进入产品，恢复后原始摘要
  `9979a53743b8887e6a65dffc1c428fe67ba38f30664e902b1a6e0d47cdbe1822` 不变。
- 真实仪器四槽 `OK (4 tests)`，55.509 秒：原 IM 展开/更新/搜索、普通文字分隔，
  新长脚本，以及 Creator/IM 三态/三段/真实触摸/像素对照。无跳过或用例失败。
  Android 实际解析环境另外执行了上述八项畸形参数/结果断言。
- 长脚本 2876 UTF-16 字符、2882 UTF-8 字节，走真实 JNI reducer→自有 SQLite→
  生产 IM 行。先单卡摘要、再工具卡、再详情；标题一行，脚本仅一个 TextView。
  参数、目录与输出分别核对；原始选区 0..2876 提取字节精等；数据库重开后的
  canonical JSON 与 command/cwd 均不变。系统剪贴板未读取或改写，未声称实际复制按钮验收。
- 已取得并逐张查看 13 张 owned Activity/列表 PixelCopy PNG，保留两份 JSON 回执。
  短内容实图核对三段；长脚本首段与后段选区实图核对标题无重复和原文连续。

本次构建用命令级 4GiB heap/1 worker，正常与隔离构建均成功。首次证据采集脚本
将外部目录 JSON 交给 run-as 读取，得到无效内容并退出；仪器原始日志已明确四槽通过。
改用 shell 读取这一自有 external-files 路径，严格校验 JSON/PNG，补取完整证据，
没有为采集故障重跑或掩盖用例。原错误、所有 RED 与 297 OOM 日志保留。

小证据及回执在 `.cache/android-tool-fields-20261205/`：`jvm-frozen.json`、
`device-collected.json`、`final-proof.json`、`device-evidence/`；正常包原件保留。
测试覆盖合成无付费数据、生产视图及本机数据库；未读取正常用户会话或触发供应商请求，
不以此代替任意外部发送端的实时端到端验收。Mac/iOS 与共享 Qt 验证仍独立记录。

验收后逐包核对设备 APK 摘要，仅卸载本轮 isolated.test / isolated；清除本轮临时
installer XML。正常 298 原包/数据保留，恢复前台后仍为 PID 17100。同目录两个自有
隔离 APK 副本按完整路径、非重解析点和摘要核对后移除 1693787232 字节；
正常 APK、六份正式 Skill 和活动构建缓存不动，小证据保留。
