# macOS 视频真实缩略图与附件气泡内时间

2026-12-08。用户反馈普通 IM 发送的视频只有深色播放占位图，随后要求附件时间放在气泡内部右下角。基线 `f3fc6f017`，本记录随本次产品提交冻结；不修改正在运行的用户 App 或已发布 5.0.6 资产。

## 原因与修改

`createVideoCoverImage` 原来只调用系统缩略图接口，而该接口仅实现 Windows，macOS 分支无条件返回空图，于是 Mac 永远上传播放占位封面。这是封面生成缺失，不是视频未发送。

系统缩略图不可用时，改为复用已有进程内 `maiImageDecodeFile` 视频首帧入口，最大 1080px，复制返回的 RGBA 后依约释放；首帧确实无法解码才使用原有占位。没有引入 AVFoundation 第二套提取实现、外部 ffmpeg CLI 或第三方依赖。

旧 Mac 已发出的封面可能已是占位图；本地原视频存在时，卡片优先用既有 MessageImageLoader 后台取真实帧，失败回退 SDK 封面。缓存、并发合并及目标身份校验沿用原加载器，不写回/伪改历史消息。只有远端占位封面且本地原视频缺失时，仍无法凭空恢复真实帧，点击播放和原下载反馈保留。

非行内时间（图片、视频、文件、语音、审批/工具内容）统一作为 bubbleLayout 最后一行右对齐，不再作为 bubbleRow 旁边的额外列。普通文本原有行内时间、日期格式、原文和附件载荷不变。

## 本机验证

复用 `.cache/remote-tool-cards-20261202/build`；本轮记录 `.cache/im-peer-switch-jitter-20261208/`。

- `video-cover-green-r2.log`：VideoCoverImage 全套 9/0，包括有效 mp4 生成真实蓝色首帧、损坏/缺失视频仍给可发送封面、比例/SDK 必填字段。首轮新增测试误将自有蓝色视频判作灰度亮图，改为核对既有素材真实 RGB 蓝色后通过；原失败日志保留。
- `media-ui-green.log`：新附件槽、原高 DPI 封面槽 + init/cleanup 4/0。自有图片/视频/文件三种气泡均检查时间 QLabel 的父级为气泡且矩形落在内部；旧暗色封面 + 可读原蓝色视频最终显示真实蓝色像素。
- 已查看 `video-cover/attachments-with-internal-time.png`：三类时间均在灰色气泡右下角，视频已是实际首帧而不是暗色播放占位。
- `media-regression.log`：日期、原视频物理像素、新附件、原工具摘要、逐帧切会话几何五函数 + init/cleanup，共 7/0。
- 正常 maichat OFF/OFF 构建成功，`--smoke` 退出 0。

Windows 系统缩略图仍优先使用既有实现，新增共用首帧回退待 Windows 本端验收；没有将 Cocoa 结果当作 Windows 通过。没有替换用户运行中的 macOS App；用户当前旧安装版尚不会自动获得这些改动。
