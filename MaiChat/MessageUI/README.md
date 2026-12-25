# MaiChat MessageUI（Skia 共用消息列表）

IM 消息、创作中心本地 session、创作中心远端 session 三个界面共用同一份消息模型和
Skia 排版/绘制代码。iOS、Android 宿主只负责提供字体管理器、Unicode 实现、画布
（Metal / GL surface）、滚动与手势、输入法和无障碍。

## 分层

- `MaiMessageUI.h`：与平台无关的 `Row` / `ListStyle` 数据模型。三个来源的适配器把
  各自协议消息映射成 `Row`（正文、行内时间、工具卡、工具组头、活动行、审批占位等）。
- `MaiMessageUISkia.h`、`MaiMessageUISkiaRenderer.cpp`：Skia + SkParagraph 的排版与
  绘制。间距、分隔线、气泡、时间、工具组样式只在这里实现一次。
- `tests/MaiMessageUISkiaSample.cpp`：合成数据离屏渲染，输出 PPM 供人工核对。

## 构建

先按 `../third_party/skia/UPSTREAM.md` 编译 Skia，然后：

```sh
cmake -S . -B ../../.cache/messageui-build -DMAICHAT_SKIA_OUT=<skia ninja out> -DBUILD_TESTING=ON
cmake --build ../../.cache/messageui-build
```

目标平台为 iOS 与 Android（macOS 桌面端仍用 Qt，不使用 Skia）；macOS 宿主离屏样本仅用于开发期对照。iOS/Android 宿主、选区/无障碍/输入法、媒体和审批卡仍在接入中。Android 端使用 Skia 的 ICU/HarfBuzz 组合，届时按
`UPSTREAM.md` 补齐 externals 并调整 GN 参数。
