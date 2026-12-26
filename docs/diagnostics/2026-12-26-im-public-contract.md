# IM 公共层拆分与启动配置验证

2026-12-26，macOS arm64，22:55 至 23:15。桌面与共享头文件为 `6c8bfde56`，Swift 装配为 `2613086a1`，联调包含工作站独立提交 `bc8f6dcc6` 和 `5ddf5375e`。

## 复现与结果

- 旧版公共消息类型与工作站 SDK 放在同一目录，桌面应用直接解释 HTTP 收件页，iOS 状态类创建具体 SDK 并按偏好分支。预期业务只接收公共接口，启动配置在进程内固定。
- 将公共层移至 [MaiChat/IM](../../MaiChat/IM/README.md)。独立 CMake 测试用两种发送实现执行相同业务方法。检查 IMContractTest 的动态依赖，仅有 libc++ 和 libSystem。公共头文件不包含平台 SDK 或 HTTP 端点。
- 独立 SDK 构建运行 4 项 CTest，两次启动分别锁定默认和自研偏好，同一进程给出相反选项及故障响应都不改变选择。C11、C++17 分别从安装目录编译链接通过。发布端 11 个离线测试通过。自研服务的双账号 C++ 与 SQLite 合成联调通过，存储请求用测试替身。SessionIM 4 项、原生 WSS 路由及本地目录测试通过。
- 以独立 Git 索引从 `ca32d69a2` 依次应用 Windows 工作站与公共层补丁。在 Qt、IM、MaiIM、SessionIM、VERSION 及版本脚本范围内，分别与 `5ddf5375e`、`6c8bfde56` 比对一致。在独立缓存只解压交接源码包，原生 SDK 构建和 4 项 CTest 均通过。
- Qt 使用现有 mac-local-history-20261209 构建目录。麦作 Release --smoke 退出 0，Session 通道 6 项、普通应用 87 项、腾讯适配 54 项、工作站定向 4 项通过，含初始化清理。普通收件测试检查入库后触发监听、失败不跨线路补发。开发机 Homebrew 库仍有旧系统最低版本链接警告，未对外打包。
- iOS 复用独立的 device-derived。工程登记 IIMClient.swift 和 IMClientFactory.swift 后，generic/platform=iOS 无签名 Release 345 于 23:11:54 编译成功。模拟器采用 ios-current，初次因旧 Pods 最低目标版本不符合当前工具链范围停止。指定 IPHONEOS_DEPLOYMENT_TARGET=16.0 复跑。iOS 26.5 下 SocialLoginUITests 的 testGroupCreationTextAndPrivateChatIsolation、testSwitchingAccountClosesOldGroupAndHistory 两项通过。查看 4 张测试截图，确认菜单、已选好友、群发与成员回复、私聊和群聊独立显示。运行的是隔离测试数据，未连接真实账号。

没有将本次构建覆盖到真机，没有推送、部署、公证或发布。跨账号自动执行与真实 OSS 仍无端到端结论。Windows 和 Android 由对应负责人按本轮源码分别验证。旧版验收结果不能代替新版结果。
