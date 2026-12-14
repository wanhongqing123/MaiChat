# OpenAI 型号与主模型目录调整

起点 1e7a3102c。正常 iOS 创作中心的更多面板选 OpenAI 时只有 GPT-6.1 Sol，另有本机和 Particle 免费入口。目标是列出六个确切型号，选中后路由到原 OpenAI Responses 并使用当前账号凭据，重开保留原选择；去掉本地与免费主模型及内置大权重，不把已有记录静默转到付费模型。使用隔离目录和回环服务验收，不调用真实供应商。桌面同一目录核对。

## 选择依据与实现

2026-12-14，产品 8aa03285b，包含 Android 同事的 aaf71e756。按 [OpenAI 型号目录](https://developers.openai.com/api/docs/models) 及 [推理参数说明](https://developers.openai.com/api/docs/guides/reasoning) 在现有 Responses 线路上保留 GPT-6.1 Sol，增加 [GPT-6.3 Astra](https://developers.openai.com/api/docs/models/gpt-6.3-astra)、[GPT-6.2 Astra](https://developers.openai.com/api/docs/models/gpt-6.2-astra)、[GPT-6.2 Sol](https://developers.openai.com/api/docs/models/gpt-6.2-sol)、[GPT-6.1 Terra](https://developers.openai.com/api/docs/models/gpt-6.1-terra) 和 [GPT-6 Luna](https://developers.openai.com/api/docs/models/gpt-6-luna)。按精确 ID 登记，六款均采用 1,050,000 上下文和 128,000 输出上限，产品沿用低、中、高、超高、最高五档。账号授权取决于供应商。

iOS 创作中心右上角保留 DeepSeek、智谱 GLM、Claude、OpenAI。移除内置主模型构建阶段和 GGUF 文件的应用打包，保留原始源码资源、独立推理库及许可。原本地或免费会话不自动改用收费型号，需主动重选。桌面新建、选择和远程查看面板同步新目录，未更新已发布的 5.0.11。未清理设备上历史用户文件。

## 证据和限制

- 先扩展 MaiOpenAiSolTests，旧代码在新增型号、容量和档位断言失败。修正后 MaiAgent 八套及专项共 9 个 CTest 通过，TMPDIR 使用 /private/tmp。移动适配层在已启动的 iOS 模拟器直接运行 MaiMobileSessionModelTests --sol，217 项检查无失败，六款各五档共 30 次 OpenAI 回环请求，缺少凭据时不向其他线路派发。复用原构建目录后恢复 MAICHAT_MOBILE_TESTS=OFF。
- Mac 桌面构建通过，远端菜单 9、运行时 18、新建菜单 3，Cocoa 主窗口另跑 4 项，含初始化和收尾及重复用例。桌面客户端未安装、未发布。Windows 与 Android 的同源验证交由 house-maichat。
- iPhone 14 Pro Max 模拟器，首轮图文用例仍断言原 OpenRouter 的 session_id，改为按 OpenAI 协议检查 prompt_cache_key、store=false、加密推理续接及不携带 OpenRouter 字段。最终连续 8 个 UI 用例通过，查看了提供商、六项选型、图文回包截图，覆盖每个 ID、旧型号、权限、横屏、Claude、远端回执和重启恢复。图片通过专用测试按钮进入实际队列，未测试键盘发送。凭据和模型为本地替身，无真实付费请求。
- iOS 4.0.4（269）真机 Release 通过深度严格验签，应用内无 GGUF。按应用目录文件长度合计，268 为 1,930,470,909 字节，269 为 534,126,856 字节。主程序 SHA256 39b985c6b5bb6cbbbbdeeb53ba91a77f834d54301e48c5022c279f3ae852848f。09:14 原配对 iPhone 14 Pro Max 保数据覆盖升级成功，设备回读 269，启动后两次核对 PID 44101 及安装目录一致。未打开用户真实会话。验收和安装记录在本机 .cache/ios-openai-269。
