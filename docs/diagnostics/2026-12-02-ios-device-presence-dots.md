# iOS 设备分组状态圆点

2026-12-02，在 `7c28dbe49` 基线上修改会话目录的设备分组标题。在线和离线状态使用同尺寸4pt圆点，分别采用系统绿色和灰色。标题的无障碍标签继续包含状态和会话数量。圆点自身隐藏于辅助功能树，避免重复播报。

## 实际验证

用普通 MaiChat target 的 Debug 模拟器构建，在自建 iPhone 14 Pro Max、iOS 26.5 模拟器运行。测试复用现有离线会话目录和在线远端问题 fixture，均为自有合成会话。新增 `testDevicePresenceDotsKeepAccessibleStatus` 在两种状态下打开目录、检查标题无障碍状态，并保存真实标题控件截图。独立运行退出0，测试通过。开发者已查看两张截图，可见状态字被圆点替代，名称和数量正常。3×截图中的绿色区域为12×12像素，与4pt匹配。

构建版本为4.0.4（239），App及Debug执行镜像、Swift源文件的SHA记录在 `.cache/desktop-hover-divider-20261202/ios-presence-proof.json`。最终模拟器构建使用正常ad-hoc签名，实际启动和界面检查通过。物理iPhone在连接列表中为unavailable，本轮没有真机安装验收。

## 构建恢复和保留失败

- Xcode 27.1拒绝旧Pods的8/9/12最低系统配置，构建命令统一指定16.0，与App现有最低系统一致。
- 复用构建缓存中的Lame目标留有libtool元数据，但静态归档缺失，安装返回71。清理该生成目标后重建，恢复完整模拟器构建。
- 第一次关闭签名的模拟器包启动被系统以Invalid Page拒绝。改用正常ad-hoc签名重新构建后，上述界面测试通过。
- 同批额外运行原有 `testRemoteSessionShowsOwnerAndPreservesCurrentConversationWhenOffline`，等待旧的完整离线提示文案失败。当前源码没有该完整文案，失败时UI层级仍保留“A 历史消息 79”。该用例记录为失败，未更改其断言或相关业务。状态圆点的独立用例记录为通过。

原始构建日志、失败记录、xcresult和标题截图保存在 `.cache/desktop-hover-divider-20261202/`，平台构建复用 `.cache/ios-current`。临时模拟器在本轮验收后清理。
