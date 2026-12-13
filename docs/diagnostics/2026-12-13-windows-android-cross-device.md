# Windows Codex 与 Android 创作中心配对验证

2026-12-13 22:27–22:52，Windows 11 x64，Qt 6.12 Release，Rust 1.99.1。主仓 f2bab75d34fe6119e13ce792eae7ff07848786ab，产品 75bde4df8，子模块 16b4790ce9ca12c03a678d6610150f1fb0f456ea。原提交 Windows 定点通过，Android 配对尚有两个阻塞问题。下述修正仅在隔离构建验证，附 [候选补丁](2026-12-13-windows-android-sync-candidate.patch)，未应用到主仓产品源码。

## 原提交

复用 r311 缓存，保留已有 Qt 工作区改动。首次编译的 maichat.exe SHA256 为 0cb8dcf4467c6133344b8bd02ac5d5c0b2e0173dc5dadf3f0b7386ffc9c3ecfd。部署目录 DLL 为 720d64c5534cf61dc0a293ef091476b61163bf862da0f1b21fb2bf247afe045f，helper 为 148a0dfc68fe044f26d31f3613dba4fed0270394dfde02205bc82b7a99a87a99，分别与 Cargo 输出相同，DLL 能力值 2047。部署检查通过，5 个二进制、138 项 PE 导入及 Qt 插件。

- 原生独立桌面主窗口 PID 33196，desktopOnlyOpensNativeThreads 3 项通过。进入创作中心前已有空目录登记，新建两条后回到首条，其草稿保留。
- 原生独立桌面 PID 34456，sync-owner、sync-owner-stop 定点 4 项通过。完整宿主工具组 32、运行时 18、自动远端历史 9 项通过，统计含初始化与收尾，定点与全组重叠。验证了新建、原始输入回执、重复请求、陈旧停止、跨会话审批拒绝、当前轮次停止、重连和重建后历史 ID、账号失效。后台操作未触发前台选中信号。
- Node 同步服务、WebSocket 和路由测试 29 项通过。未重跑 Mac 记录中的旧版远端面板全组。

## 跨端复现

使用仓库本地内存账号及同步服务，桌面和手机分别使用 windows 和 android_phone 登录槽，经 127.0.0.1 WSS 连接。桌面运行 desktop_codex_host_tools_test 的 phone-ui-owner，使用真实 Windows Codex DLL、回环 Responses 模型和假 IM 收件方。测试脚本默认登录 mac，隔离副本切换到 windows。设备名只是测试标签。后续改用 Owned Windows 标签和 Android 目录支持的 gpt-6.1-sol / high，避免将 owned-host-model 假型号的配置报错混作产品故障。

Android 使用 Robolectric API 34 的实际 AIAssistantPanel、AIAssistantController、AndroidSessionSyncCoordinator 和持久队列。自有测试替代本机模型初始化、账号凭据和 JNI 传输，用 JDK WebSocket 验证自签证书并转发原始帧。未伪造远端目录、历史、审批及运行状态。初次 JDK 网络类被 Android 编译环境拒绝，后单独编译测试辅助类。两次预检建立连接但未发 presence，改为推进测试主循环时间后稳定读到目录。此处不覆盖 Android 真机、真实网络代理、系统证书及 JNI 网络栈。

1. **新建回执早于服务端登记。** 原提交配对进程 PID 18032。点击 Android 抽屉中的远端加号，收到 session_create 成功后立即读取历史，返回 404，界面显示 Session is unavailable。DesktopCodexBackend 先发送 syncEvent 再刷新目录，DesktopCodexSyncHost 收到 session_started 即返回成功，而服务端在 presence 落库后才允许历史查询。原定点等待了目录，未覆盖这个间隙。新增暂扣首个非空目录回执的测试，两个同步用例在原实现上都提前收到成功，均失败。隔离修正等待包含新线程 ID 的目录登记回执后再完成原请求，原有超时和去重继续生效，两项复测均通过。
2. **新轮次被旧显示 ID 拦截。** 只修复新建顺序后，第一轮允许一次、模型续答、重开历史和原始消息 ID 均通过。第二轮连续两次复现 Windows 发出审批但 Android 没有显示。日志记录 Android 收到 busy=true、一个审批，真实 turnId 排序小于此前 cx 开头的展示 ID。Android 用旧 MaiAgent 的规则将展示 ID 与执行轮次比较，误判新任务已结束。Windows 配对测试本身仍会通过，因为它仅检查模型请求停在三次，无法独立证明手机点了停止。新增 Android 定点在原代码上失败。隔离修正给消息携带原 turnId，Android 分离展示顺序和轮次判断，兼容旧格式。新旧轮次、迟到历史、分页、同步和提交定点共 49 项通过。

## 修正候选的结果与边界

配对第 4 轮，Windows PID 13316，宿主用例 3 项通过，完整宿主工具组另跑 32 项通过。Android 面板实际点击远端新建、发送、允许一次，再关闭控制器、重新连接并读原历史。核对第一条文字只出现一次，顺序和 ID 一致。再次发送后出现另一个审批，点击停止，客户端发出带当前 turnId 的 stop，收到空审批和空闲状态。两次连接、四次历史读取、两次 prompt、一次 permission、一次 stop。未使用真实账号、未发线上 IM 或调用收费模型。看过目录、首轮审批、历史、第二轮审批和停止后截图。手动停止后工具摘要仍显示「有失败」，应另行核对取消状态。远程附件、引用、工作区切换和工具原始详情等未作为支持项。Android 忙时普通文字排队路径发送 prompt，本次没有证明按原轮次 steer。

原 Android 额外六组测试共 85 通过、12 失败。远端同步 24、队列 17、提交 10、工具详情 15、分片 5 均过，抽屉 14 通过、12 失败，涉及 11 个图片场景和一个问答显示场景。与此前 5d9335210 相比 Android 目录无改动，未将这些失败判定为新回归或已修复。

原始证据在本机 .cache/cross-win-1213 和 .cache/android-video-scrub-20261201/cross-android-*.log。候选补丁不包含临时配对服务、JVM 网络替身和测试型号改写。测试结束后恢复隔离编译目录的源码到 f2bab75d3 并重建，原同步定点再次通过。没有安装或替换用户客户端、改账号、改版本号或发布。
