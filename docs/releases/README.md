# MaiChat GitHub Release 发布流程

正式版和预发布版共用此流程。仓库固定为 `wanhongqing123/MaiChat`。保留已有应用打包、签名、验收和校验清单要求。新增的两套 MaiIM SDK 必须随应用一次公开。默认仅本地构建，取得发布授权后才执行远程步骤。

## 1. 冻结版本并在两端分别构建

两机检出同一份已验收源码。使用 `vX.Y.Z` 或 `vX.Y.Z-预发布后缀`，后缀可用英文字母、数字、点和连字符。确保子模块提交可用。按平台运行一条构建命令，以下版本仅作示例，构建前应把两机的 MaiChat/VERSION 与标签的数字部分核对一致。

```bash
python3 MaiChat/MaiIM/build-sdk.py --target darwin-arm64 --tag v7.1.14
```

```powershell
python MaiChat/MaiIM/build-sdk.py --target win32-x64 --tag v7.1.14
```

构建运行原生 CTest 后输出到 `.cache/maiim-sdk/releases/v7.1.14/`。各端独立核对本机产物。汇集到一台机器时可额外用 `python3 MaiChat/MaiIM/release.py verify --tag v7.1.14` 离线验收四件。

| 平台 | ZIP | 校验文件 |
| --- | --- | --- |
| macOS arm64，最低 11.0 | `MaiIM-SDK-7.1.14-darwin-arm64.zip` | `MaiIM-SDK-7.1.14-darwin-arm64.zip.sha256` |
| Windows x64，MSVC Release /MD | `MaiIM-SDK-7.1.14-win32-x64.zip` | `MaiIM-SDK-7.1.14-win32-x64.zip.sha256` |

独立 SDK 必须通过 C 和 C++ 会话入口的链接测试。发布校验会检查归档索引中是否定义了原生会话、QUIC 和依赖符号。清单中的 `session_system_links` 指明消费端需链接的系统库。

标准 sha256sum 文件含一行小写十六进制摘要、两个空格、ZIP 基名和 LF。ZIP 无外层目录，只含 `include/MaiIM.h`、`lib/libMaiIM.a` 或 `lib/MaiIM.lib`、`LICENSE.MaiChat`、`LICENSE.nlohmann-json` 和 `manifest.json`。SDK 和桌面应用共用 [MaiChat/VERSION](../../MaiChat/VERSION)。仅在该文件更新三段数字版本。SDK 清单的 `version` 和标签的数字部分必须一致。预发布后缀保留在 `release_tag` 和资产名。详见 [SDK 接入文档](../../MaiChat/MaiIM/README.md)。

## 2. 同一草稿接收应用及 SDK

发布负责人核实远端标签已指向本机 HEAD。若已有对应草稿，复用其数字 ID。否则在完成授权后用已登录的 GitHub CLI 创建草稿，传入已验收的应用包、校验清单和应用发布说明。说明沿用产品变动、系统要求、签名及安装提示。SDK 段落由发布入口自动追加。

```bash
gh release create "$tag" "$app" "$checksums" --draft --verify-tag \
  --repo wanhongqing123/MaiChat --title "MaiChat $tag" --notes-file "$notes"
gh release view "$tag" --repo wanhongqing123/MaiChat --json databaseId,tagName,isDraft
```

将同一个草稿 ID 和标签交给两端。各端补齐各自的应用产物，再执行本机 SDK 上传命令。以下示例中把 123 替换为实际草稿 ID。

```bash
python3 MaiChat/MaiIM/release.py upload --id 123 --tag v7.1.14 --target darwin-arm64
```

```powershell
python MaiChat/MaiIM/release.py upload --id 123 --tag v7.1.14 --target win32-x64
```

上传只追加同名不存在的文件，避免误覆盖。若失败，先核对草稿实际资产，保留已验证的文件。缺单件时，经核对后可只向该草稿补传缺件。重新验收前保持草稿。不要上传本地构建目录、日志、凭据或未授权的安装包。

## 3. 发布负责人回读并公开

先确认应用交付清单、全部安装包及对应校验结果。暂停其他上传和编辑。仅在获得本次发布授权后由负责人选择一个模式执行。预发布使用下例，正式版按授权改用 `--latest` 或 `--no-latest`。

```bash
python3 MaiChat/MaiIM/release.py publish --id 123 --tag v7.1.14 --prerelease
```

脚本核对远端标签、草稿 ID 和状态，要求有应用资产且上传全部完成。从 GitHub 按资产 ID 回读两套 ZIP 和摘要，校验大小、GitHub 摘要、标准校验行、包内文件、平台架构、ABI、源码和提交。最后复核草稿未变，保留原说明并追加两平台下载与校验链接，在同一次请求中公开。任一检查失败都不会发起公开请求。若最终请求遇到网络中断，先核实实际发布状态。发布后按原流程从公开链接独立下载复验并记录。

该限制由仓库发布脚本执行。不要通过网页或其他 CLI 命令绕过检查。日常回归使用 `python3 MaiChat/MaiIM/tests/test_release.py`，测试只操作临时目录和模拟 GitHub 响应。
