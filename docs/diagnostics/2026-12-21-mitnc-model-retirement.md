# MITNC-1.0 声明与 Claude 型号下架

2026-12-21，上海时间 13:47 至 14:44。主仓基线为 `ef25a601f`，测试对象为本记录所在提交。验证环境为 macOS arm64，使用现有构建目录。

## 复现与预期

1. 打开桌面、iOS、Android 的主模型菜单，检查旧的 Fable 5.2、Opus 5.5 和供应商分组。预期无法选择这些型号。
2. 以包含旧型号和 xhigh 的会话切换到模型设置，尝试继续发送、改用正常型号。预期原会话保留，重选前不发请求，重选后可继续使用。旧设备只读回执不得变成有效的切换确认。
3. 用本机测试服务、凭据读取计数器和自定义路由分别请求原型号、大小写变体及带命名空间的型号。预期没有凭据读取或 HTTP 请求。

## 定位和处理

旧目录登记了两个型号，移动端及桌面端又分别登记了选项。仅删除选项时，显式配置的路由和直接构造的 Responses 请求仍可用。基线下新增的 MaiModelClientTests --retired-models 断言失败。现在共享目录、路由、请求构造和会话派发检查型号标识，清除相关的模型特有缓存和容量配置。旧会话读取与新选择分开处理。规则只检查可见型号字符串，不识别代理隐藏的后端。

[上游许可](https://github.com/the-shop/mitnc/blob/main/LICENSE)与根目录 LICENSE 逐行对比仅版权行不同。版权行使用 2026 MaiChat contributors。第 2(c) 节保留独立使用者条款，仓库贡献限制单独列入 AI_USAGE.md，README 和两份协作入口同步指向规则。未改动第三方或子模块的许可，未配置托管平台访问控制。

## 验证结果

- MaiAgent 的 MaiModelClientTests、MaiCoreTests、MaiTurnRunnerTests、MaiContextCompactorTests、MaiStoreTests、MaiPermissionTests、MaiToolLoopTests、MaiInputQueueTests、MaiSessionMigrationTests 通过。沿用同一构建的核心库另行编译运行 MaiContextBuilderImageTests、MaiCustomPatchWireTests、MaiDeepSeekWebToolsTests，均通过。
- Qt 6.12.0 的控制器、会话面板、远程同步定向测试分别通过 44、9、12 项，含初始化和清理。面板测试等待异步历史刷新后再检查型号。MaiChat 7.1.3 本地构建在隔离目录以 offscreen 运行 --smoke，进程 88117 退出码 0。可执行文件 SHA-256 为 `0f4bc8af37ef1f269d677b08bd56c8cae6d41e27aa6b62e196ea56c8d4ba0f8d`。
- Android arm64-v8a Debug 原生构建和 38 组助手单元测试通过，共 337 项。iOS arm64 Release 真机目标编译及签名验证通过，可执行文件 SHA-256 为 `c3f748c2542789cc498d7be71fe4791cd574f2edbbfc6d2ee4db852ab40232c9`。另用 Swift 单独验证实际设置结构和远程型号校验函数，覆盖 4 个停用标识、旧档位、错误协议和 10 个可用型号。移动适配器会话测试源已编译，未单独链接执行。未安装或启动手机应用，未在 Windows 实机测试，未调用真实模型服务。
- 额外用桌面构建内的 Codex 动态库运行 desktop_codex_host_tools_test，62 项通过，2 项失败。sync-connector 在 DesktopCodexHostToolsTest.cpp 第 1134 行等待共享房间历史消息超时，sync-owner 在第 1454 行等待重连后恢复消息超时。将本次改动涉及的 8 个生产 C++ 编译单元替换为基线源码重新编译并优先链接，使用同一夹具和动态库分别复测，两个断言均在相同行失败。未修改该同步逻辑或降低断言要求。
