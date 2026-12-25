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
