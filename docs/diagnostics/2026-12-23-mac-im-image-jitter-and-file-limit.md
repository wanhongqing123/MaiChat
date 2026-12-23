# Mac 桌面 IM 切换会话抖动与腾讯附件上限

2026-12-23 北京时间 20:39 复测。macOS 27.2 arm64，Qt 6.12.0。基线 `f2b4299ec`，腾讯错误提示 `0d127cca7`，缩略图修复 `0088c381b`。

## 切换到带截图的会话

在两个有历史的联系人之间切换，观察最新一条正文、上方图片占位和更早消息补齐时的相对位置。预期图片替换占位后正文位置保持不变，上翻后新消息不会把阅读位置拉回底部。

- 27.6 秒原录屏中约 10.57、12.53、18.40 和 23.03 秒切换回带图会话。约 10.73–11.73 秒和 18.60–18.87 秒图片出现时，消息区仍发生竖向位移，侧栏与输入区稳定。
- 在 `main_window_layout_test` 的 `peerSwitchKeepsTheLatestMessageStableDuringDeferredHistoryFill` 用两个合成联系人各 80 条历史复现。末尾 30 条中放入 7 张 1600×1000 自制图片。修改前纯文本末条底部稳定在 612，图片用例在 2 倍屏上记录的图片控件逻辑高度依次出现 200、300、290、325、329。
- `MessageImageLoader` 缓存按物理像素解码的图像。原先直接交给 QLabel 后，控件按 1 倍尺寸计算布局，超过预留的 280×200 逻辑区域。历史图片陆续返回时列表反复重排。现在在显示副本上设置适配预留区域的像素比，保持小图原尺寸，不修改共享缓存。200% 界面缩放下，600 像素宽图适配 560 时实测标签返回比例 1.07，宽度超过预留值约 0.75。比例按百分位向上取整后复测通过。
- Cocoa 原生窗口连续切换三次，采集 66 帧并抽帧查看。首帧为占位，其余 65 帧蓝色图像像素边界完全一致。三次绘制采样中图片控件均为 `QRect(504,143 360x200)`，末条底部为 612。离屏 1、1.25、2 倍均通过。并行运行其他测试时纯文本用例一次未收集到两次重绘，未放宽断言，单独重跑原生窗口用例 18 项通过，含图片对齐、原图预览、滚动和历史补齐。

## 手动发送文件

从桌面会话选择附件发送，预期 SDK 接受时正常发送，拒绝时说明具体限制。现场 19:17:22 记录一次腾讯 SDK 返回 7005，无法从这条记录确定附件类型或字节数。

`MainWindow` → `RemoteIMApplication::sendFileTo` → `TimSdkRemoteIMClient::sendFileWithOrigin` 未对普通手动发送另设大小门槛。下载缓存和工具入口的检查独立。依据[腾讯 IM 错误码 7005](https://cloud.tencent.com/document/product/269/1671)与[使用限制](https://cloud.tencent.com/document/product/269/32429)，单文件、视频上限 100 MB，图片、语音上限 28 MB。只在 SDK 拒绝后为图片、视频和文件显示对应提示。使用 FakeTimSdkApi 回放三类 7005 和 7006，确认其他错误沿用原提示。

## 验证范围

复用 `.cache/mac-local-history-20261209/build/bin/MaiChat.app`，隔离目录执行 `--smoke` 退出 0，版本 7.1.10，PID 22044，主程序 SHA-256 为 `4bec3bc700ee531f7e0ad0a23ba84c942d65c9852bb4a64aad7415bbde2a9c5d`。CTest 的 tim_sdk_remote_im_client、remote_im_application、message_image_loader、conversation_message_view、conversation_source_view 五组通过。运行中的 /Applications 版本仍为 7.1.9，PID 90413。未替换安装、未发布。使用隔离的桌面窗口和本地合成历史，未用线上账号发大文件，未在 Windows 或移动端实测。临时帧和测试数据不入库。
