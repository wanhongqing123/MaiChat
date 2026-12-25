# Skia（MaiChat 消息界面共用绘制）

- Upstream: https://github.com/google/skia
- Commit: `21dc7d41d8e010f4cee892b8d38c4e311c440bd2`（2026-12-25）
- License: BSD-3-Clause，见 `LICENSE`
- 用途：iOS、Android 的消息界面（IM、创作中心本地与远程 session）共用的一份 2D 绘制和文本排版实现。
- 归属：MaiChat 界面层依赖，由本仓库直接跟踪；不建 Git 子模块，不进入 MaiAgent 核心构建。

## 导入范围

从上游源码包导入以下目录，源码未改动：

- `include/`、`src/`、`modules/`、`gn/`（含 `gn/toolchain/`）、`experimental/`、`example/`、`BUILD.gn`、`BUILD.bazel`、`LICENSE` 等构建所需文件。
- 未导入测试、GM、bench、docs、site、infra、resources、tools、bazel、platform_tools、fuzz、dm、rust、toolchain 以及任何构建产物。

## third_party/externals（按 Skia DEPS 固定版本）

只保留当前构建所需的源码子集：

- HarfBuzz：`9cb1fee51069b206effb4736e443b038d230789d`，已导入 `third_party/externals/harfbuzz/src/` 与 `COPYING`（MIT）。
- ICU 78.2：Skia DEPS 期望提交 `d578f2e8b7bd5938e21cfb6bf15c079e0aa5b738`（来自 Chromium 的 ICU 镜像），只导入 `third_party/externals/icu/source/common/`、`third_party/externals/icu/source/i18n/unicode/` 与 `LICENSE`（MIT）。这是 `third_party/icu_bidi` 需要的 ubidi 子集；如换成完整 ICU 或更新版本，须记录来源与校验值。

未导入的 externals（freetype、expat、libjpeg-turbo、libpng、libwebp、zlib、wuffs、dng_sdk、piex、dawn、angle、vulkan 等）在 GN 参数中显式关闭。

## 构建参数（iOS / macOS）

使用 Skia 自己的 GN 和 Ninja（GN revision `b2afae122eeb6ce09c52d63f67dc53fc517dbdc8`）。在 `MaiChat/third_party/skia` 目录执行：

```sh
gn gen <outdir> --args='target_os="ios" target_cpu="arm64" ios_use_simulator=true ios_min_target="16.0" is_debug=false \
skia_enable_tools=false skia_enable_android_utils=false skia_use_lua=false skia_use_jpeg_gainmaps=false \
skia_use_partition_alloc=false skia_use_icu=false skia_use_apple_unicode=true skia_use_harfbuzz=true \
skia_use_expat=false skia_use_libjpeg_turbo_decode=false skia_use_libjpeg_turbo_encode=false \
skia_use_libpng_decode=false skia_use_libpng_encode=false skia_use_libwebp_decode=false \
skia_use_libwebp_encode=false skia_use_dng_sdk=false skia_use_piex=false skia_use_wuffs=false \
skia_use_zlib=false skia_use_perfetto=false skia_use_metal=true'
ninja -C <outdir> skia skparagraph skshaper skunicode
```

- iOS 真机去掉 `ios_use_simulator=true`；macOS 宿主去掉 `target_os`/`target_cpu`/`ios_*`。
- 输出：`libskia.a`、`libskparagraph.a`、`libskshaper.a`、`libskunicode_apple.a`、`libskunicode_core.a`、`libicu_bidi.a`、`libskcms.a`、`libharfbuzz.a`。
- 首次构建需要 GN 工具；建议给 `out` 选忽略目录（例如仓库根 `.cache/skia-out/<name>`）。
- 2026-12-25 在本机（11 核 M 系 Mac）实测：macOS arm64 约 2.5 分钟（975 步），iOS 模拟器 arm64 约 3 分 17 秒；带 `-g` 的 `libskia.a` 约 378 MB / 758 MB，接入时应关闭调试信息或链接时裁剪。
