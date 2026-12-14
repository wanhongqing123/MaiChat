# iOS 审批消息宽度与命令可读性

2026-12-14 22:21 至 22:27，上海时间。在 iPhone 14 Pro Max 模拟器（iOS 26.5）复现，基线 c7044d2f1，修复 c321e9ff3。复用 .cache/ios-current 的 Debug 构建（270）。最终 MaiChat.debug.dylib SHA-256 为 `6773911f89408277565d3aea291cfd583ea8799bd25419d7323222842fc64a59`。

## 复现与证据

收到一条带时间、工作目录、说明和长命令的 IM 审批消息。查看三个按钮，再点击模拟的“同意并记住”。预期正文占满可用宽度，命令结尾和复制按钮均可见，处理后不再提供操作。测试使用本地合成消息，不执行命令或写入授权。

原先 MarkdownTrailingDate 使用横排容器，审批内容的 Markdown、操作区和时间被展开成三个相邻视图。430 点宽的界面上，待处理按钮仅约 161 点宽，代码复制按钮右边界在 x=182；处理后仍只有 x=261。对照截图与用户所示的窄列一致。

## 修复与回归

独立审批使用纵向布局。按钮置于正文下方，最小高度 44 点。审批状态和时间共用底行。仅审批消息中的代码开启展示换行，原始命令、复制内容、审批 ID 和决定逻辑保持原有路径。

通过 AIAssistantUITests 中的 testApprovalUsesFullMessageWidth 检查命令末尾、按钮位置和宽度、可点击性、处理后状态及时间。testSharedCodeHorizontalScrollKeepsCopyHeaderInPlace 验证普通代码块保留横向滚动，testCreatorAcceptedDeliveryHasNoTransientLabelButFailuresRemain 回归共用消息视图的投递状态。三项通过。已查看模拟器前后截图，测试日志与截图留在 .cache/ios-approval-1214。以上结果限模拟器，未覆盖用户真机或改动公开发布包。

## 22:34 真机无线更新

用户要求通过同一 Wi-Fi 更新已配对的 iPhone 14 Pro Max。于 2026-12-14 22:33:57 至 22:34:56 使用 devicectl 完成原位安装、启动和回读。安装前后连接类型均为 localNetwork，隧道协议 TCP。未卸载应用或清除数据。

复用真机 DerivedData，从主仓 `4c1662981` 构建包含 `c321e9ff3` 的 Release arm64。签名深度严格检查通过，主程序 SHA-256 为 `1ac3b0e3b824e899afc871a63a0e7ef581dcdd6d223d3a7e25a881ad994dc1c2`。设备清单由 4.0.4（270）变为 4.0.4（271），安装目录与回执一致。启动后间隔四秒两次查询，PID 46162 均指向新目录内的可执行文件。真机验证止于版本和启动，未进入用户聊天或执行审批。操作记录保留在本机 .cache/ios-wifi-271。
