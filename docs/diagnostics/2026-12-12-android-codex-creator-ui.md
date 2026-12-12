# Android Codex 创作中心与303真机交付

Windows/Android 端，2026-12-12。基础正式提交 `6cc95ac92c69cd592b9598de6d5633ccde51a605`，SDK exact `02eee6f1e3a4f88b7949e09a0f10147b719bca00`；本轮 Creator UI 尚在其上的工作树，不能将基础提交当最终 GUI 来源。桌面 5.0.10、iOS 与 Mac 用户 App 未操作。

## 界面与执行边界

创作中心可选择 MaiAgent 或 Codex。原自研页面保留，Codex 直接调用共同进程内 C API；两者共享已获批的账号工具服务，Codex 不额外创建自研 Agent 来借工具。消息正文、工具组、字段和审批使用现有 IM/Creator 共用 `MessageRowView`，不新增 Markdown 渲染器。

Codex 会话、消息、part、turn、分页游标和审批/问题 nonce 均来自原 Core。普通队列受理不清草稿；只有对应原始 receipt 才清除其提交版本。UI 新输入有修订号，旧快照和旧回执不得覆盖较新编辑。历史/缓存没有权限，动作还须通过原 live callback 与当前账号/视图 lease。

Source actor 的独立复核发现并修正了：发布中提前取得另一选择的 epoch、排队草稿因切页而丢失、放弃读取后字段永久 loading、重复重试产生孤立 runtime、目录丢失后续 cursor，以及重建 runtime 后遗留 sending/creating。新增九个确定性 Source 回归以实际 Source 方法与显示 DTO 驱动，shadow 仅替换调度/传输/账号 I/O，首次实跑 9/0。页 reducer、消息行作用域、工具组保留原成员 ID 的控制分别实跑通过；实际目标 UI 的后续结果不能用这些 unit 数字替代。

## 自有物理 UI 路径

PKD130/API35，设备 `89VCD65LEYTGROW8`。为避免触及真实账号/付费供应商，显式 `maichatOwnedCodexUi=true` 且 isolated Debug 才产生独立包 `com.kongshang.maichat.codexui`。Release 和普通 Debug 默认关闭。验收包账号端点仅 `127.0.0.1:18390/v1/`，模型仅 `127.0.0.1:18392/v1` 的原 OpenAI 型号，假 UserSig 不连接腾讯；云盘/同步也不借真实服务。正常 `com.kongshang.maichat` 没有替换或清数据。

先在系统安装页核对本任务 APK 后点击继续安装，首次 `am start` 在安装结束前失败的前置记录保留，未称已启动。正常短信表单输入自有假手机号/验证码，通过原 `auth/sms/challenge`、`auth/sms/verify` 与账号 API 建立状态，不直接写 UI/后端状态。第一次地址被原传输策略拒绝，原失败截图和日志保留；仅为专用构建增加精确 loopback 白名单，原生产/其他地址拒绝控制仍过。

实际点击创作中心、Codex、新建、输入和发送，完成：

- 原始宿主账号 key 获取一次、正确供应商 Authorization、两条普通会话的 Core 回复和 receipt 清草稿；未用 Codex/ChatGPT 登录。
- A→B→A 返回原正文及 A 的未发送草稿，未把正文或草稿串到 B。
- 实际 `maichat_list_contacts` 经原 Android 账号工具和 session 返回空联系人，结果进入第二次 Core 请求；非 JNI 返回假 contacts。展开工具组只显示成员，点成员后逐字段读取原存储的 `{}` 参数和真实空联系人结果，模型请求计数不增加。
- 实际写工具审批先出现原命令和选择；点击 Deny，原 Core 收到拒绝后继续，未发送 IM，未宣称送达。
- 实际 `request_user_input` 产生两选项问题；点击第二项提交，原 Core 收到第二项，后续供应商响应回显第二项。未从历史构造问题句柄。
- 实际 64 次 SSE delta/约 32 秒/最终 4096 字符的长正文，切到原 A 再返回可读完整正文，服务器仅一次该流请求，没有自动重发。

最后一项同时暴露 follow intent 被程序重排误改为 history：返回位置是正文开头。修正后重编专用 APK 并再次实际 A/B/A，已逐图看完最终 COMPLETE 与末行位于 composer 上方；图为 `owned-ui-stream-fixed-return.png`。用户滚动才修改跟随意图，布局增长保留原意图，定位有 render/touch generation 门禁。

三次录屏尝试均未成功，不报告录屏通过。系统拒绝 `/data/local/tmp` 与 Download 写入，stdout H264 方式超时。最后的自有 screenrecord PID18164 被系统拒绝信号清理，media_projection 读回无活动投屏；未绕安全策略、重启设备或操作其他进程，清理边界仍需记录。

证据仅自有数据，位于 `.cache/android-codex-20261212/owned-ui-*.png`、`owned-ui-first-server-status.json` 及构建 receipts。实际页面输入对应 `codex-owned-creator-ui-auth-green-20261212` APK 的工作树快照；后续修正必须重编后再验，不借此前截图覆盖新来源。专用 helper 只记录端口、计数与布尔结果，不记录 key、token 或 provider 正文。

## 最终代码回归与失败保留

二次独立只读审查补出两项实际 RED，同一用例修后通过：running 工具旧字段响应清除了 completed 新请求的 loading；native queue 拒绝 history/live admission 时没有后续事件释放 loading。字段现在绑定原 requestId + 当前 native detailRevision，旧成功/失败均不能覆盖新 owner；原读取拒绝即释放状态，同一 owner 只保留一个 live snapshot 请求。

正常默认开关最终 `codex-normal-final-ui-regression-green-20261212` 实跑 13 套/67 项/0 失败（18.831s），含 Source11、Page7、14 共享工具逐项与票据过期拒绝、账号/凭据/原鉴权/已受理账号清理。14 工具矩阵执行真实 Java 分派与本地 SQLite/IM 队列/附件副本；外部传输、云 JNI 和凭据为 fixture，不等于真实云盘或 Tencent 送达。此前实际 APK→JNI→原 Core 三项 loopback 原始结果仍独立保留，不混成普通 UI 数字。

原正常组首次 65/1，唯一账号清理失败在 SQLite WAL 创建。只读诊断取得自有数据库路径长度257，随后短 temp 对照仍失败（256）；仅将测试唯一数据库名的前缀缩短，UUID 与全部清理/隔离断言不变，原组2/0、最终全组67/0。产品 DB 源码未改，原失败/XML/路径记录均保留。

版本行改为 Android 4.0.4/303。真实付费供应商、实际允许后的 IM 送达、真实云盘服务和16KiB设备仍未验，不将专用验收包当这些路径的验收结果。

## 普通App实际保数据交付

产品提交 `71370a83086d99b5cb223bfcb31ca5c130645609`；推送首次 fetch-first，保留拒绝事实，正常合并远端为 `58d296b6cfbff6e2b2b84cdaca39d8308fc59cda` 后 push0。两者 Android 树精等；远端共用协议新增原始 command duration/exit code，已按合并树重新正常 NDK 构建，未借此前 APK。iOS 源只是保留远端提交，本端没有编译、安装或控制 iOS。

最终普通 Debug APK 源 exact58d、SDK exact02eee6，版本4.0.4/303，包名 `com.kongshang.maichat`，1836306639B，SHA256 `8ac3e1968a4ff5cccdafa4c9a330efcb6a24b90cfe5e4ec9d2cca14f47d409c6`。实际 BuildConfig 中 OWNED_CODEX_UI/USE_LOCAL_UI_AUTH 均false，无 isolated 后缀。双ABI Rust库及4份许可逐项SHA精等；apksigner完整验证exit0（Android Debug证书，v2签名），不称发行密钥签名包。

23:26:24在PKD130/API35上 `adb install -r -t` 成功0，保留首次安装时间2026-11-12 23:40:21，无卸载或清数据。首次脚本安装后仍按旧字段名解析userId，实际设备返回appId，KeyError原样保留；只补只读确认和普通launch，不重复安装、不倒改原回执。普通无额外参数启动0，PID21373间隔3秒两读一致；设备base.apk SHA精等本地候选。后续真实点击创作中心→Codex，catalog ready、8型号菜单可读并取消；未点击付费Send/真实IM发送。保留原自研页与消息列表，不读取用户正文作fixture。

实际普通进程maps中Codex库来自该新codePath，arm64库SHA `2ca5cd436a2ee5931bf16d62da1127af6acbf889a125f4fe23a3cbd504d4f170` 精等本轮生产库。原arm32 CLI也已在同机实际加载执行，普通App主进程为arm64，不能称arm32普通GUI已验。正常截图为 normal303-confirmed-home/creator-entry/codex-entry/model-menu，均自行看过；本地供应商整轮GUI证据仍单独属于已说明的专用验收包。

回执 `.cache/android-codex-20261212/normal303-postinstall-confirmed-device.json`、`normal303-creator-runtime-proof.json` 与 `normal-303-integrated58d-apk-proof.json`。只读保护核：原skill WIP SHA仍9979a537…，Qt子模块及其他工作不动。没有向mac-maichat发送任何消息。

## 本任务临时资源收口

正常包核验后，停止自有9790/9791服务，移除本任务两项adb reverse；卸载本任务新建的codexui包，预先存在的isolated及正常包保留。固定/realpath核对后删除本任务设备CLI目录（原du约2022MiB），删除已核本地重复.so输入1346840720逻辑字节，保留原始失败、截图、源码、receipts、可复用生产输出及native-final。普通PID21373不变。自有录屏PID18164仍被系统拒绝清理，media_projection无活动；没有通过重启设备或绕系统权限扩大影响，该残留单独保留为未收口边界。
