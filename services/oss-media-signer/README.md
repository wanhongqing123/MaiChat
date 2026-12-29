# MaiChat 素材签名服务

当前服务提供独立的火山 Ark Assets 素材接口，使用服务器持有的 AccessKey 签名。
已有方舟可访问的 HTTPS 图片或视频 URL 时，可直接在指定素材组创建素材，不需要 OSS。
本地 JPEG/PNG 和 MP4/MOV 由 App 取得短期 PUT/GET 链接后直传私有 OSS，
再由服务器用 `CreateAsset` 登记。客户端等待 `GetAsset` 返回 `Active`，然后将
`asset://<ID>` 交给 Seedance；签名 GET 链接仅供方舟导入素材使用。文件字节不经过
签名服务或腾讯 IM 云文件服务。真实 Bucket 的导入过程仍需实盘验证。

## AI 视频圈专用签名（默认关闭）

`MAICHAT_VIDEO_CIRCLE_ENABLED=1` 且账号鉴权成功后，`POST /sign-upload` 的
`purpose=video_circle` 才为 MP4 签发专用 `video-circle/<账号>/...` 私有对象的
15 分钟 PUT 链接，**不返回普通素材的 24 小时读取链接**。账号服务在 loopback
使用 `MAICHAT_VIDEO_CIRCLE_INTERNAL_KEY` 调用 `POST /video-circle/verify`、
`/video-circle/read`、`/video-circle/delete`；分别核对对象 HEAD 信息、签发
60 秒 GET URL、删除撤回或下架对象。视频字节由客户端直接上传到 OSS，播放
由客户端直接读取 OSS，签名服务只处理控制信息。

启用前需给专用 RAM 身份补 `video-circle/*` 的 `oss:PutObject`、`oss:GetObject`、
`oss:DeleteObject` 权限；HeadObject 使用 `oss:GetObject`。视频圈上传要求
`x-oss-forbid-overwrite: true`，必须保持 Bucket 版本控制为未开启状态，并在真实 OSS
核对重复 PUT 返回 409。完成管理员值班与真实 OSS 回归后才可启用。
OSS 官方说明见 [PutObject 防覆盖请求头](https://help.aliyun.com/zh/oss/developer-reference/putobject)
和 [HeadObject 权限](https://help.aliyun.com/zh/oss/developer-reference/headobject/)。
当前普通素材的既有前缀、签名有效期和路由不变；默认开关为关闭。
已有账号素材清理命令扫描视频圈对象时需显式加 `--include-video-circle`，先只读
预览，再用 `--execute <账号> <同一账号>` 执行；该前缀还需 OSS 列举权限。

## 私人图片与视频云盘 Multipart 签名（默认关闭）

账号服务通过 loopback 并使用 `MAICHAT_CLOUD_DRIVE_INTERNAL_KEY` 调用本进程的
`/cloud-drive/{init,sign-part,list-parts,list-uploads,complete,abort,verify,read,thumbnail,delete}`。
`MAICHAT_CLOUD_DRIVE_ENABLED=1` 才会启用，且请求对象名必须严格在
`cloud-drive/<账号>/YYYY-MM-DD/<UUID>.<后缀>` 下；后缀仅允许 mp4、mov、m4v、jpg、
jpeg、png、webp、heic，后缀与 MIME 必须一致。`sign-part` 为指定
OSS upload ID 与 partNumber 签发 5 分钟 PUT URL，并把该片的准确
`Content-Length`（V4 additional header）及 `Content-MD5` 绑定进签名。
账号服务的完成操作先校验 OSS ListParts；本服务调用 CompleteMultipartUpload 时
要求禁止覆盖，并提供 HEAD 核验、私有 60 秒 GET、按需缩略图签名和删除。
云盘原件按账号剩余空间和 OSS 分片规格校验，M4V 保留后缀与 `video/x-m4v`。
`session-attachments/` 和 `session-temp-images/` 仍保持原来的 2 GB/20 MB，
普通素材、头像、视频圈的限制也不随云盘改变。
新云盘图片可关联一个客户端生成、最多 2 MB 的隐藏 JPEG；其对象键仍在同账号原有
`cloud-drive/` 前缀下，复用 init/sign/list/complete/verify/read/delete，不新增 RAM 前缀
或媒体代理。账号服务控制两对象的归属、完整性、清理租约和总配额；JPEG 完成后关闭
自己的 Multipart ID，避免删除后复用简单 PUT 链接。关联 JPEG 直接签私有 read URL，
不把 100 MB 原图交给默认 20 MB 的 OSS 在线缩图能力。
20 GB/8 MiB 最多 2385 片；内部 `/cloud-drive/complete` HTTP 适配层及 JSON handler
都允许最多 1 MiB 元数据，并保留 10000 片和连续片号/ETag 校验。其他 HTTP 请求仍保持
原有 4 KiB 预算。这里只签控制信息；实际图片、视频和 JPEG 均由客户端直传 OSS。
缩略图的固定 OSS `x-oss-process` 参数参与 V4 签名：图片缩到 320 像素内并转
JPEG，视频取第 0 毫秒画面。媒体字节不经本进程。OSS 视频截帧仅支持 H.264/H.265
且按调用计费；调用端需要缓存和失败占位图。
`list-uploads` 只接受内部密钥、有效账号 ID 和该账号下的完整视频对象键；
它分页调用 OSS ListMultipartUploads，但只返回**精确匹配该键**的 upload ID，
不向 App 开放桶内列表。账号服务用它核对删除后的未完成分片；分页或 OSS
核验失败时保留待清理记录，不能释放容量。

发布此协议时应与支持关联 JPEG 的 Auth 配对部署，并保留旧小图片的处理回退。若需
回退，先停止新上传并由新版 Auth 把原文件及关联 JPEG 的精确键清理确认；不能让旧版
Auth 忽略辅助对象后删除元数据。新增元数据列保持可读，不擅自还原或删除真实云端对象。

创作中心会话附件使用同一个私有桶与上述签名接口，但对象键位于独立的
`session-attachments/<账号>/YYYY-MM-DD/<UUID>.<后缀>`。原私人云盘只列出
`cloud-drive/`。会话附件可签发图片、视频、音频及普通文件的私有读写 URL，
普通文件固定为 `application/octet-stream`，不开放 OSS 公共读或列桶权限。
上线前以 `scripts/upgrade-session-attachment-ram.py` 只读核对现有 RAM 策略；
使用 `--apply` 才会新增默认策略版本，并且脚本只接受仓库记录的旧策略原文。
聊天存储桶的清理策略见下节。再用隔离账号验证真实 OSS 的小文件上传、下载、删除与账号清理。

### 聊天原件生命周期

普通聊天、群聊与工作站共用私有的 `studio-mail/`。内部 `/cloud-drive/studio-delete` 仅接受本账号前缀下的单个原件，使用内部签名身份，删除后 HEAD 确认不存在。普通会话附件走 `session-attachments/` 原有分片清理流程。签名服务需要这两处的精确对象删除及元数据读取权限。下载和缩略图签名收到 `expires_at` 后按剩余整秒截短，剩余不足 1 秒拒绝签发。

在授权的 ECS 管理环境中先核对过期范围。两个前缀中已超期的历史对象也会被删除，包括旧版本只删除了数据库索引的对象。备份的是规则，不能用来恢复已删除文件。默认只读预检，第二条命令仅在授权实际修改时运行，备份路径须为新文件。

```sh
node scripts/upgrade-chat-file-lifecycle.js --confirm-bucket=maichat-private-cloud-drive-gz-20261025-f346b709
node scripts/upgrade-chat-file-lifecycle.js --confirm-bucket=maichat-private-cloud-drive-gz-20261025-f346b709 --apply --backup=/root/maichat-chat-lifecycle-before.json
```

规则只处理 `studio-mail/` 与 `session-attachments/`，均按 OSS 对象年龄设置 7 天过期并中止 7 天未完成的分片。允许升级旧的 `maichat-session-attachments-abort-multipart-8d` 规则，其他冲突、前缀重叠或版本控制状态不明时停止。工具与临时图片规则共用 `scripts/private-bucket-lifecycle.js`，部署工具时需一同携带。应用前备份并复核全桶规则，写入后回读比对。保留个人云盘的未完成上传策略以及 `session-temp-images/` 原有一天策略。

OSS 规则异步生效，按对象年龄执行，消息到期时先由应用拒绝读取。更新服务代码本身不会启用存储桶规则。

云盘只读取 `MAICHAT_CLOUD_DRIVE_OSS_BUCKET`、`MAICHAT_CLOUD_DRIVE_OSS_REGION`、
`MAICHAT_CLOUD_DRIVE_OSS_ACCESS_KEY_ID` 和
`MAICHAT_CLOUD_DRIVE_OSS_ACCESS_KEY_SECRET`，不回退到素材桶或素材 RAM 凭据。
正式私人云盘 Bucket 为 `maichat-private-cloud-drive-gz-20261025-f346b709`
（广州，Standard/LRS）；请给它配专用 RAM 身份。素材、头像与视频圈继续使用
原 `MAICHAT_OSS_*` 配置。在生产启用前必须用真实私有 Bucket 验证 OSS 对长度
签名、MD5、禁止覆盖以及版本控制未开启状态的行为，配置 RAM 所需的 PutObject、GetObject、DeleteObject、
ListParts、AbortMultipartUpload 和 ListMultipartUploads 权限，以及
`cloud-drive/` 未完成 Multipart Upload 的生命周期清理（上传会话有效 7 天，清理规则
可设为 8 天）。广州地域的 Standard Bucket 目前仅支持 LRS，创建时应显式指定，
不能套用其他地域的 ZRS 配置。运营备份清理命令须显式加
`--include-cloud-drive`，先预览再执行；它同时扫描该账号目录中的对象与未完成上传。
本地 fake OSS 测试不能代替生产 OSS 验收。

缩略图真实 OSS 验收用 `scripts/cloud-drive-thumbnail-probe.js`，必须显式传
`--run`、专用桶/地域、`--env-file=/etc/maichat/cloud-drive.env`、一次性测试账号 ID
及相同的 `--confirm-account`，再传不含用户内容的 H.264 MP4 和 PNG 小样本；可选
`--heic-file` 验证 iPhone 图片。探针只在测试账号目录写随机对象，检查签名缩图响应确实是
JPEG，再按精确对象键删除。若 OSS 清理不确定，它留下 root-only recovery journal；
使用相同桶、地域和账号参数加 `--recover=<journal basename>` 重新核对并清理。
此探针不读取用户云盘视频，也不测试 Dolby Vision 等未受 OSS 截帧文档支持的编码。

`scripts/provision-cloud-drive-ram.py` 创建的
`/etc/maichat/cloud-drive.env` 是 **root:root 0600 暂存配置**，脚本不会部署、
重启服务或开启功能。当前 systemd 系统服务以 `User=maichat` 运行，但
`EnvironmentFile=` 由系统服务管理器从自己的文件系统读取后传给服务进程；
无需把密钥文件改成 `maichat` 可直接读取。完成 RAM 身份核对后，可在
`maichat-media.service` 的 drop-in 中增加
`EnvironmentFile=/etc/maichat/cloud-drive.env`，保持文件 root:root 0600；
不要在 `ExecStart` 或以 `maichat` 身份执行的脚本里 `source` 这个文件。
也可在 root 下将所需变量安全合并到现有 root:root 0600 的
`/etc/maichat/media.env`。以上两种方式都须先核对实际 systemd 单元配置、
再重载和重启服务；`MAICHAT_CLOUD_DRIVE_ENABLED` 保持为 `0`，直到真实
OSS 与三端验收全部通过。systemd 行为见
[systemd.exec EnvironmentFile](https://www.freedesktop.org/software/systemd/man/latest/systemd.exec.html)。

## Remote Session 临时图片

新用户或助手消息中的图片 part 在首次增量发布时上传一次，复用上述私有桶、Multipart 接口及
`MAICHAT_CLOUD_DRIVE_*` 配置；对象独立放在
`session-temp-images/<账号>/YYYY-MM-DD/<UUID>.<图片后缀>`。只接受 jpg、jpeg、png、webp、heic、gif
及对应的精确图片 MIME，账号必须与对象前缀一致。该前缀不提供普通文件或视频上传。
账号服务负责精确 Session/message/part 授权、持久化发布身份及首次预留起固定 24 小时到期时间；
viewer 不发送 `image_prepare`，历史回填和查看图片不会触发上传或重新上传。媒体字节由客户端直传 OSS。

内部 `/cloud-drive/read`、`/cloud-drive/thumbnail` 和 `/cloud-drive/sign-part` 为该前缀签名时，
必须传原始 `expires_at`（Unix 毫秒整数）。缺少或非法值返回 400；剩余不足一秒返回 410 和
`error_code:image_expired`。真实 OSS GET 签名及返回有效期均不超过
`min(60,floor((expires_at-now)/1000))` 秒，part PUT 签名不超过
`min(300,floor((expires_at-now)/1000))` 秒。刷新签名不会延长图片寿命。普通会话附件采用七天规则，个人云盘保持原策略。
过期后的对象仍可通过原有 exact-key list/abort/delete/HEAD 路径清理。已完整下载的本地缓存可以继续显示；
没有缓存的过期图片显示“图片已过期”。物理删除使用账号服务清理与 OSS 生命周期兜底，二者均不承诺在
24 小时时刻同步完成；业务读取到期后即拒绝签名。

部署前先完成现有持久 Session 附件 RAM 升级，再在可信 ECS 管理员环境中对下列专用升级工具只读预检。
`upgrade-session-temp-image-ram.py` 只接受仓库已审阅的现有策略，并仅增加临时前缀的现有 OSS 操作权限。
执行需显式 `--apply --backup=<新文件>`，它会备份完整策略、再次读取检测变化、创建完整的新默认版本，
随后读回核对；不会创建 AccessKey 或改写已有备份。

```sh
python3 scripts/upgrade-session-temp-image-ram.py
python3 scripts/upgrade-session-temp-image-ram.py --apply --backup=/root/session-temp-image-ram-before.json
node scripts/upgrade-session-temp-image-lifecycle.js --confirm-bucket=maichat-private-cloud-drive-gz-20261025-f346b709
node scripts/upgrade-session-temp-image-lifecycle.js --confirm-bucket=maichat-private-cloud-drive-gz-20261025-f346b709 --apply --backup=/root/session-temp-image-lifecycle-before.json
```

生命周期工具仅为 `session-temp-images/` 增加专用规则，分别设置完成对象 `Expiration.Days:1` 与未完成
Multipart `AbortMultipartUpload.Days:1`。它先 GET 全部规则并保存备份，再次 GET 检测漂移，PUT 完整合并列表，
最后 GET 核对全部规则；`PutBucketLifecycle` 会替换整份列表，因此任何重叠或已有专用规则差异都会停止操作。
该工具不更改 `cloud-drive/` 与 `session-attachments/` 的规则。OSS 生命周期是异步兜底清理，
一天规则不等于首个预留时间起精确 24 小时删除。
工具在首次读取和备份后的写入前均核对 Bucket 从未启用版本控制；Enabled、Suspended 或无法确认
时停止，因为仅过期当前对象不足以清除历史图片版本。工具不会改变 Bucket 的版本控制配置。

本地验证使用 `npm test`，RAM 工具另跑
`python3 scripts/upgrade-session-temp-image-ram.test.py`。测试只使用 fake OSS/RAM 和本地假凭据签名，
不能代替部署后的私有桶、权限、生命周期与目标客户端验收；上述命令说明本身不会启用线上规则。

## 阿里云侧准备

1. 创建**私有** OSS Bucket。当前目标是 `maichat-ai-video-resource`，地域
   `oss-cn-guangzhou`。给 `ark-asset-inputs/`、`seedream-inputs/`、
   `minimax-inputs/`、`kling-inputs/` 和 `wan-inputs/` 设置生命周期规则。
2. 创建专用 RAM 身份，仅授予该 Bucket 的 `ark-asset-inputs/*`、
   `seedream-inputs/*`、`minimax-inputs/*`、`kling-inputs/*` 与 `wan-inputs/*` 对象
   `oss:PutObject`、`oss:GetObject` 权限。不要使用主账号 AccessKey。将下面的
   `YOUR_BUCKET` 换成实际 Bucket 名称后，可作为 RAM 自定义策略的起点：

   ```json
   {
     "Version": "1",
     "Statement": [{
       "Effect": "Allow",
       "Action": ["oss:PutObject", "oss:GetObject"],
       "Resource": ["acs:oss:*:*:YOUR_BUCKET/ark-asset-inputs/*",
                    "acs:oss:*:*:YOUR_BUCKET/seedream-inputs/*",
                    "acs:oss:*:*:YOUR_BUCKET/minimax-inputs/*",
                    "acs:oss:*:*:YOUR_BUCKET/kling-inputs/*",
                    "acs:oss:*:*:YOUR_BUCKET/wan-inputs/*"]
     }]
   }
   ```
3. 可以在函数计算运行 `index.handler`，也可在普通 Linux 云服务器上运行
   `node server.js`，由 Nginx 为其提供 HTTPS 入口。运行环境使用 Node.js 20 及以上；
   OSS 功能需要执行 `npm ci --omit=dev` 安装依赖，只有 Ark Assets 时不需要 OSS SDK。
4. 在**服务器受限环境文件**配置：

   | 名称 | 内容 |
   |---|---|
   | `VOLC_ACCESS_KEY_ID`、`VOLC_SECRET_ACCESS_KEY` | 火山 Assets API 签名凭据 |
   | `VOLC_ARK_PROJECT_NAME` | 方舟项目名，默认 `default`，须与生成任务使用的项目一致 |
   | `MAICHAT_AUTH_PORT` | 本机账号服务端口，默认 9100；素材操作会用账号 Bearer 向它核验权限 |
   | `MAICHAT_OSS_BUCKET`、`MAICHAT_OSS_REGION` | 可选，OSS Bucket 与地域 |
   | `ALIBABA_CLOUD_ACCESS_KEY_ID`、`ALIBABA_CLOUD_ACCESS_KEY_SECRET` | 可选，专用 OSS RAM 身份 |
   | `MAICHAT_CLOUD_DRIVE_OSS_BUCKET`、`MAICHAT_CLOUD_DRIVE_OSS_REGION` | 云盘独立私有 Bucket 与地域；启用云盘时必填 |
   | `MAICHAT_CLOUD_DRIVE_OSS_ACCESS_KEY_ID`、`MAICHAT_CLOUD_DRIVE_OSS_ACCESS_KEY_SECRET` | 云盘专用 RAM 凭据；启用云盘时必填 |

   可以用 `openssl rand -hex 32` 生成令牌。长期 AK/SK 只放服务器配置，不填在
   MaiChat App，也不要提交到仓库。服务器只监听 `127.0.0.1:9000`，公网通过 HTTPS
   反向代理访问；素材请求只接受已登录账号的 Bearer 令牌。预留的火山 IAM API Key 另存于
   `/etc/maichat/volc-iam-api-key.json`（仅 root 可读），当前服务不会加载它。
   若使用函数计算，HTTP 触发器也必须保留鉴权；
   若改用现有业务后端，保持下面的接口格式即可。

## 服务职责

`POST /sign-upload` 和 `POST /ark-assets` 接收当前登录账号的 Bearer 令牌，
本进程调用本机账号服务 `GET /v1/media/authorize` 校验权限。
模型 API Key 与临时凭据由独立的 `services/model-credentials` 进程签发，
本进程不保存供应商模型 Key，也不下发任何共享服务令牌。

## Ark Assets 素材接口

`POST /ark-assets` 的 JSON `action` 支持 `list_groups`、`create_group`、
`get_group`、`create_asset`、`get_asset`、`list_assets`、`begin_real_validation`、
`get_real_validation`。`list_groups` / `list_assets` 可带 `group_type=LivenessFace`
查询本账号真人组，默认 `AIGC`。`begin_real_validation` 用服务器固定的 CallbackURL
向方舟创建一次性 H5Link；本人完成认证后，用返回的 BytedToken 调
`get_real_validation` 取得 GroupId。H5 回调页为
`GET /maichat/portrait-auth-callback`，不展示或记录 BytedToken。
`get_group` 接收 `group_id` 并用方舟 `GetAssetGroup` 查询组信息，可核对返回的
`GroupType` 是 `AIGC` 还是 `LivenessFace`。
`create_asset` 接收 `group_id`、方舟可访问的 HTTPS `url`、可选名称和可选的
`asset_type`。`asset_type` 只接受 `Image` 或 `Video`，省略时使用 `Image`；
服务端分别传给方舟 `CreateAsset` 的 `AssetType` 字段。
可选 `expected_group_type` 只接受 `AIGC` 或 `LivenessFace`。提供此字段时，
服务端先调用 `GetAssetGroup` 核对实际组类型，不符或查询失败就不创建素材；
真人视频应传 `expected_group_type=LivenessFace`，以免写入 AIGC 组。
`get_asset` 返回实际异步状态，只有
`Active` 的素材 ID 才可作为 `asset://<ID>` 给 Seedance 使用。服务端不返回
AccessKey，且不接收文件字节。已登录账号的 App 可通过共享 C++ 上传工具先把
工作区 JPEG/PNG 或 MP4/MOV 直传 OSS，再将限时读取 URL 交给本接口。
素材类型参见[方舟私有形象库官方指引](https://docs.volcengine.com/docs/ark/private-virtual-avatar-library-guide-preview?lang=zh)。

## App 使用方式

App 登录后使用当前账号会话访问素材接口，不需要输入服务地址或共享令牌。
`ark_assets` 可经 `/ark-assets` 列出、创建和查询素材；
已有 HTTPS URL 不要求 OSS。`upload_image` 从 App 工作区读取 JPEG/PNG，向签发服务
取短期 URL，再用共享 C++ 直传 OSS。`upload_video` 对 MP4/MOV 采用同一路径，
待 Ark 素材进入 `Active` 后才能供 Seedance 使用。三端的 `ark_assets` 共用
MaiAgent C++ 上传与服务端接口；模型 Key 则由账号服务分别下发。

## 签名接口

请求：`POST /sign-upload`，Header 为 `Authorization: Bearer <账号访问令牌>`、
`Content-Type: application/json`，Body 示例：

```json
{"filename":"clip.mp4","size_bytes":20300000,"purpose":"ark_asset_input"}
```

响应包含 `upload_url`、`upload_headers`（包括 Content-Type）和 `read_url`。
客户端按响应 Header 将**文件字节** PUT 至 `upload_url`；OSS 返回 2xx 后，
才把 `read_url` 交给方舟。PUT 链接有效 15 分钟，GET 链接有效 24 小时；
每次请求使用随机对象名，Bucket 保持私有。服务允许 JPEG/PNG（不超过 30 MB）、
MP4/MOV（不超过 200 MB），以及 Wan3 参考文档 DOC/DOCX、XLS/XLSX、
PPT/PPTX、PDF、TXT、KEY、PAGES、NUMBERS、MD（不超过 100 MB）。
`purpose` 为必填，只能取服务端固定值：`wan_input` 允许上述图片、视频和文档，写入
`wan-inputs/`；`ark_asset_input` 只允许 JPEG/PNG、MP4/MOV，写入
`ark-asset-inputs/`；`seedream_input` 只允许图片，写入 `seedream-inputs/`；
`minimax_input` 允许图片和视频，写入 `minimax-inputs/`；`kling_input` 允许图片和
视频，写入 `kling-inputs/`；`im_avatar` 仅允许不超过 2 MB 的 JPEG/PNG，写入
`avatars/`。头像不设置到期自动删除规则。
缺少用途、未知用途或用途与文件类型不符时
返回 400。对象路径由服务器生成，
请求中的路径或前缀字段不能覆盖它。上线新客户端前，先为上述五个目录部署 RAM
权限与生命周期规则，并让全部调用方带上用途字段。
实际 Bucket 用量与访问权限仍应在阿里云控制台监控。

## IM 头像

已登录账号使用 `purpose=im_avatar` 请求 `/maichat/sign-upload`，将图片直传私有
OSS。上传成功后，将响应里的 `avatar_url` 写入腾讯 IM 自身资料的 `faceURL`。
`avatar_url` 是固定的 `https://ichat.life/maichat/avatars/...` 地址，不包含
临时 OSS 签名；各端读取头像时，该地址返回 302 到 5 分钟有效的 OSS GET 链接，
图片字节不经过 MaiChat 服务。头像对象名使用随机 UUID，新头像产生新 URL，旧头像
继续可读，避免影响已同步的 IM 资料与本地缓存。

参考：[OSS 预签名 PUT 上传](https://help.aliyun.com/zh/oss/developer-reference/upload-objects-using-a-signed-url-generated-with-oss-sdk-for-node-js/)、
[V4 签名 GET/PUT](https://help.aliyun.com/zh/oss/developer-reference/add-signatures-to-urls)、
[OSS RAM 前缀权限](https://help.aliyun.com/zh/oss/user-guide/access-control-base-on-ram-policy)、
[函数计算 HTTP 触发器](https://help.aliyun.com/zh/functioncompute/http-trigger-invoking-function)。
