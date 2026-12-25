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

## third_party/externals（按 Skia DEPS 固定提交，上游原样导入）

全部从 Skia `DEPS` 指定的上游仓库按固定提交取得（使用 googlesource 的 `/+archive/<sha>.tar.gz`，未使用其它检出的副本），保留完整内容未裁剪：

| 目录 | 上游提交 | 许可 |
| --- | --- | --- |
| `abseil-cpp` | `668779a390ada1db7ef82fe598766db13a38810b` | Apache-2.0 |
| `dawn` | `7f7184420af62692f86da5a1cfb0e9d83946fcbc` | BSD-3-Clause |
| `dng_sdk` | `dbe0a676450d9b8c71bf00688bb306409b779e90` | BSD-3-Clause |
| `egl-registry` | `b055c9b483e70ecd57b3cf7204db21f5a06f9ffe` | Apache-2.0 |
| `expat` | `6154446fccefbf3ca644894f598969113b0c7bcd` | MIT |
| `freetype` | `d68990db70d9066096c2a6af805af631a6af9ab2` | FreeType / FTL |
| `glslang` | `1d47ffa8ac4374a19b302021e216a20f22a3de92` | Apache-2.0 / BSD |
| `harfbuzz` | `9cb1fee51069b206effb4736e443b038d230789d` | MIT |
| `icu` | `d578f2e8b7bd5938e21cfb6bf15c079e0aa5b738` | MIT |
| `jinja2` | `fde3c16799bd5937e4f15aedc9037c89f96236b9` | BSD-3-Clause |
| `libjpeg-turbo` | `e14cbfaa85529d47f9f55b0f104a579c1061f9ad` | BSD / IJG |
| `libpng` | `d5515b5b8be3901aac04e5bd8bd5c89f287bcd33` | libpng |
| `libwebp` | `845d5476a866141ba35ac133f856fa62f0b7445f` | BSD-3-Clause |
| `markupsafe` | `4256084ae14175d38a3ff7d739dca83ae49ccec6` | BSD-3-Clause |
| `opengl-registry` | `14b80ebeab022b2c78f84a573f01028c96075553` | Apache-2.0 |
| `partition_alloc` | `03cc513177b4340bee3dbfd46f6dd5fdded43b79` | BSD-3-Clause |
| `perfetto` | `93885509be1c9240bc55fa515ceb34811e54a394` | Apache-2.0 |
| `piex` | `bb217acdca1cc0c16b704669dd6f91a1b509c406` | Apache-2.0 |
| `spirv-headers` | `ce4f29cd5a7b810166292fcf2bb0f7fb9918c60e` | MIT |
| `spirv-tools` | `8d1dab26c05c1074957935926f234ebc7f70c0f2` | Apache-2.0 |
| `swiftshader` | `8c473a111d30c193683b93600b6f571940800d08` | Apache-2.0 |
| `vulkan-headers` | `b32b336a4e540ca06c830c48deee337b6f5bca20` | Apache-2.0 |
| `vulkan-utility-libraries` | `eae39c3f058eca50fcb69cc7aa53e59c547d82e5` | Apache-2.0 |
| `webgpu-headers` | `706853a9da45b8e89b7ea005aa267294d115f8ce` | BSD-3-Clause |
| `wuffs` | `e3f919ccfe3ef542cfc983a82146070258fb57f8` | Apache-2.0 |
| `zlib` | `646b7f569718921d7d4b5b8e22572ff6c76f2596` | zlib |

## 必要补丁（Dawn 的 iOS 支持）

Skia 自带的 `third_party/dawn/build_dawn.py`/`cmake_utils.py` 没有 `ios` 分支，Graphite/Dawn 在 iOS 上无法配置。未改 Dawn/Tint 源码，只给 Skia 的构建脚本补了最小改动：

- `third_party/dawn/cmake_utils.py`：`get_cmake_os_cpu` 增加 `ios` → `iOS`。
- `third_party/dawn/build_dawn.py`：新增 `--ios_sysroot`、`--ios_deployment_target`，映射到 `CMAKE_OSX_SYSROOT`、`CMAKE_OSX_DEPLOYMENT_TARGET`。
- `third_party/dawn/BUILD.gn`/`args.gni`：新增 `skia_dawn_ios_sysroot`（默认 `iphoneos`，模拟器传 `iphonesimulator`）与 `skia_dawn_ios_deployment_target`（默认 `16.0`），传给 `build_dawn.py`。

## 构建参数（iOS / Android，全量功能）

Skia 只服务 iOS、Android 两端；macOS 桌面端继续使用 Qt，不引入 Skia。macOS 宿主构建仅用于开发期离屏样本对照，不是交付目标。

使用 Skia 自己的 GN 和 Ninja（GN revision `b2afae122eeb6ce09c52d63f67dc53fc517dbdc8`）。在 `MaiChat/third_party/skia` 目录执行：

```sh
gn gen <outdir> --args='is_debug=false skia_enable_tools=false skia_enable_android_utils=false \
skia_use_lua=false skia_use_jpeg_gainmaps=false skia_use_partition_alloc=true \
skia_use_icu=true skia_use_apple_unicode=true skia_use_freetype=true skia_use_system_freetype2=false \
skia_use_harfbuzz=true skia_use_expat=true \
skia_use_libjpeg_turbo_decode=true skia_use_libjpeg_turbo_encode=true \
skia_use_libpng_decode=true skia_use_libpng_encode=true \
skia_use_libwebp_decode=true skia_use_libwebp_encode=true \
skia_use_dng_sdk=true skia_use_piex=true skia_use_wuffs=true skia_use_zlib=true \
skia_use_perfetto=true skia_use_metal=true skia_enable_graphite=true skia_use_dawn=true'
ninja -C <outdir> skia skparagraph skshaper skunicode graphite
```

- iOS 真机：`target_os="ios" target_cpu="arm64" ios_min_target="16.0"`；模拟器再加 `ios_use_simulator=true`；Android：`target_os="android" target_cpu="arm64" ndk=... ndk_api=26`。
- `skia_enable_tools`、`skia_use_lua`、`skia_use_jpeg_gainmaps`、`skia_enable_android_utils` 只服务 Skia 自带开发/测试（`tools/`、`tests/`、`gm/` 未导入），不进入产品构建。
- `skia_use_system_freetype2` 必须显式 `false`，否则 macOS 会尝试链接系统 freetype 并因缺少 `ft2build.h` 失败。
- 产物：`libskia.a`、`libskparagraph.a`、`libskshaper.a`、`libskunicode_{apple,icu}.a`、`libicu.a`、`libicu_bidi.a`、`libharfbuzz.a`、`libfreetype2.a`、`libjpeg*.a`、`libpng.a`、`libwebp.a`、`libwuffs.a`、`libdng_sdk.a`、`libpiex.a`、`libexpat.a`、`liballocator_{core,base}.a`、`libdawn_combined.a`、`libskcms.a`。
- 2026-12-25/26 实测（11 核 M 系 Mac）：最小配置 macOS 约 2.5 分钟、iOS 模拟器约 3 分 17 秒；全量配置（含 Graphite/Dawn、ICU、codecs、freetype、expat、perfetto、partition_alloc）macOS arm64 约 4.5 分钟（1985 步）、iOS 模拟器 arm64 约 7 分钟（1689 步）、iOS 真机 arm64 约 7 分钟（2154 步）、Android arm64（NDK 27.3.13750724，`ndk_api=26`，Vulkan/GLES，`skia_use_perfetto=false`）约 6 分钟（2099 步），均产出 `libskia.a`、`libdawn_combined.a` 等全量静态库。
- 全量静态库带 `-g` 很大（iOS 模拟器 `libskia.a` 约 1.5 GB），接入 App 前应关闭调试信息（`symbol_level`/`-g`）或链接时裁剪。
