# MaiChat 统一账号服务

本服务与模型凭据服务、素材服务分进程部署在同一台 ECS。Nginx 负责公网 TLS；
Node 服务只监听 `127.0.0.1:9100`。验证码、密码哈希、登录会话与腾讯 IM UserSig
均在服务端处理。客户端只获得自己的短期会话凭据和 UserSig，不获得 IM 签名密钥。

## 腾讯实时语音识别 V2 凭据

`MAICHAT_ASR_APP_ID`、`MAICHAT_ASR_SECRET_ID`、`MAICHAT_ASR_SECRET_KEY` 仅配置在
账号服务环境中。三项均未配置时，ASR 凭据接口返回 503；只配置部分值或格式错误则
拒绝启动。两端在登录后通过 `POST /v1/asr/credential` 预取 STS 临时
`secret_id`、`secret_key`、`token`，统一使用 `16k_zh_en_2.0` 引擎。
Android 用临时密钥和 token 在本地为每轮新 `voice_id` 签名 WebSocket URL，保留
16 kHz 单声道 AAC（`voice_format=16`）与 `needvad=1`；iOS 通过官方 V2 SDK
`QCloudConfig` 的临时凭据初始化方式连接腾讯。
`app_id` 在响应中是数字字符串，`expires_at` 是 Unix 秒，客户端只在内存保存临时凭据。
音频和识别结果由 App 与腾讯直接传输，账号服务只处理凭据。

服务通过腾讯官方 `tencentcloud-sdk-nodejs-sts` 调用 `GetFederationToken`，
请求有效期 1800 秒，仅允许 `name/asr:RealtimeRecognition`，资源为 `*`。
实时识别只支持操作级授权，不能通过具体资源进一步缩小；临时权限仍是该策略与服务端
子账号已有权限的交集。部署使用的子账号须允许申请 STS 和执行实时识别；永久密钥
不得下发至 App。证书仅缓存在当前进程内，到期前 90 秒刷新，并合并并发 STS 请求。
STS 失败或返回失效证书时返回 503，不回退到旧证书；响应均为 `Cache-Control: no-store`。
各 ASR 凭据接口共享每账号每分钟 10 次请求的额度，包含上游失败的尝试，超过返回 429。

### 录音完成后转文字

iOS 右滑转文字使用录音文件，60 秒内整段提交，超过时限在低音量附近切段，按序拼接。按住文字输入框仍走实时识别。仅发送语音或取消时不向识别服务上传。录音直传供应商，账号服务不接收音频。

- 阿里云复用现有 NLS 临时 Token，项目需支持[一句话识别](https://help.aliyun.com/zh/isi/user-guide/restful-api-2)。
- 腾讯云[一句话识别](https://cloud.tencent.com/document/api/1093/35646)需要独立的 CAM 操作授权。确认子账号已有此权限及计费安排后才设置 `MAICHAT_TENCENT_SENTENCE_ENABLED=1`。此开关默认关闭，旧客户端实时凭据的授权不变。打开后实时凭据返回额外的 `sentence_enabled=true`，新版客户端按需调用 `POST /v1/asr/sentence-credential`。请求为已登录账号的空 JSON，响应格式同实时接口，使用单独缓存的仅含 `name/asr:SentenceRecognition` 权限的临时凭据。未启用时客户端继续使用腾讯实时 SDK。

发布顺序：先部署具备 STS 接口及上述环境配置的后端并验证凭据响应，再发布使用 STS
的新版 iOS 与 Android 客户端。本次正式停止 `POST /v1/asr/realtime-url`，该路径返回
404；仍依赖旧签名 URL 接口的客户端需要升级后才能使用语音识别。

官方依据：[实时 V2 WebSocket 参数](https://cloud.tencent.com/document/product/1093/131127)、
[iOS 实时 V2 SDK](https://cloud.tencent.com/document/product/1093/133355)、
[iOS 临时凭据初始化](https://cloud.tencent.com/document/product/1093/35723)、
[STS GetFederationToken](https://cloud.tencent.com/document/product/1312/48195)、
[ASR 接口授权粒度](https://cloud.tencent.com/document/product/1093/48422)、
[ASR 策略语法](https://cloud.tencent.com/document/product/1093/48423)。

## 阿里云实时语音识别 Token（iOS）

`POST /v1/asr/aliyun-credential` 校验现有账号 Bearer 会话和空 JSON 请求体，
返回 `{app_key,token,expires_at}`，其中 `expires_at` 为 Unix 秒。iOS 登录成功或
恢复有效会话后可预取，只在当前账号的内存保存 Token；识别时通过项目 AppKey 和
Token 直连阿里云。账号服务只签发凭据，不转发音频或识别结果。

后端专用配置为 `MAICHAT_NLS_APP_KEY`、`MAICHAT_NLS_ACCESS_KEY_ID`、
`MAICHAT_NLS_ACCESS_KEY_SECRET`。缺失或格式无效时仅该接口返回 503，腾讯接口
继续可用；不自动使用短信或 OSS 身份。AppKey 与签发 Token 的 AccessKey 必须
属于同一阿里云账号，RAM 用户须具有 `nls:CreateToken` 权限。可按最小授权原则
仅授予该 action、`Resource: "*"`，或使用包含该 action 的
`AliyunNLSSpeechServiceAccess`；不能从“短信发送可用”推断 NLS 权限也可用。

签发器使用官方 `@alicloud/pop-core` 1.8.0，向
`https://nls-meta.cn-shanghai.aliyuncs.com` 发起 `2019-02-28` 版
`CreateToken` RPC 请求。返回 NLS 语音 Token，不是 STS `SecurityToken`。
有效期以供应商的 `Token.ExpireTime` 为准，后台在进程内缓存并在到期前 90 秒
刷新，合并并发请求；失败不回退到旧 Token。接口与腾讯共用每账号每分钟 10 次
请求额度，均返回 `Cache-Control: no-store`；无效会话返回 401，频率超限返回 429。

部署先配置同账号项目与获授权的 NLS RAM 身份，再发布支持该接口的后端与 iOS。
官方依据：[服务端为移动端下发 Token](https://help.aliyun.com/zh/isi/use-cases/how-to-securely-access-intelligent-speech-interaction-on-a-mobile-terminal)、
[SDK 签发与有效期](https://help.aliyun.com/zh/isi/user-guide/obtain-an-access-token)、
[NLS 语音服务权限](https://help.aliyun.com/zh/ram/developer-reference/aliyunnlsspeechserviceaccess)。

## AI 视频圈控制面（默认关闭）

代码提供账号绑定的待审核／已公开／撤回状态、登录用户列表和短时播放入口、
举报与屏蔽、以及仅经本机管理员页操作的复核和下架。`MAICHAT_VIDEO_CIRCLE_ENABLED`
默认关闭；未设为 `1` 时 `/v1/video-circle/` 全部返回 404。开启前必须让账号服务
与素材签名服务配置**同一个**至少 32 字符的受限
`MAICHAT_VIDEO_CIRCLE_INTERNAL_KEY`，并配置实际使用的 `MAICHAT_MEDIA_PORT`。
已登录用户可用 `GET /v1/video-circle/blocks` 取回自己屏蔽的作者，随后通过
`POST /v1/video-circle/blocks/remove` 解除屏蔽；列表不包含其他用户的关系。
账号服务只通过 loopback 请求素材签名服务核对 OSS 对象、签发 60 秒读取 URL
和删除对象；视频字节不经账号服务。上传者提交的是来源任务声明，仍须管理员实际
观看、核对 AI 标识后批准。批准最早发生在提交 15 分钟后，此时原上传签名已过期；
批准前还会重新核对对象大小与类型。账号注销同步把作品从列表撤下并尝试删 OSS；失败对象
留在管理员“待清理视频对象”列表，可手工重试。
账号注销的运营清理脚本要显式加 `--include-video-circle` 才扫描该前缀；
执行前先授予该前缀的列举与删除权限，并先运行无 `--execute` 的预览。

开启时必须配置至少 32 字符的 `MAICHAT_AUTH_ADMIN_SECRET`，否则账号服务拒绝
启动；素材服务同时要求上述内部密钥。真实 OSS Bucket 须保持版本控制未开启，
并验证签名 PUT 中的 `x-oss-forbid-overwrite: true` 能阻止旧链接覆盖已上传对象。

这只是受开关保护的服务端基础能力。发布入口、三端浏览、真实 OSS、运营值班、
AI 标识与协议更新尚未完整验收前，**不要在生产环境开启**该开关或公开列表。

## 私人图片与视频云盘控制面（默认关闭）

`MAICHAT_CLOUD_DRIVE_ENABLED` 默认关闭；未设为 `1` 时所有
`/v1/cloud-drive/` 接口返回 404。开启需要账号服务和素材签名服务配置同一个
至少 32 字符的 `MAICHAT_CLOUD_DRIVE_INTERNAL_KEY`。账号服务通过 loopback
调用素材服务；图片和视频字节由三端客户端直接传私有 OSS，查看也直连 OSS。
灰度开启时，在账号服务设置 `MAICHAT_CLOUD_DRIVE_ALLOWED_ACCOUNTS` 为逗号分隔的
MaiChat 账号 ID，例如 `cloud_owner,cloud_viewer`。名单外的已登录账号访问全部
`/v1/cloud-drive/` 接口均返回 404，客户端会隐藏入口；账号注销和后台 OSS 清理仍
处理这些账号原有的云盘文件。未设置该变量或设置为 `*` 时，开启后的所有账号均可访问。
空值、无效或重复账号 ID 会使账号服务拒绝启动，避免误开放。
支持 MP4 (`video/mp4`)、M4V (`video/x-m4v`) 与 iPhone 常见 MOV (`video/quicktime`)，以及 JPG/JPEG
(`image/jpeg`)、PNG (`image/png`)、WebP (`image/webp`) 和 HEIC (`image/heic`)。
私有云盘按账号剩余空间接收原件。默认总容量仍为 10,000,000,000 字节，可通过
`MAICHAT_CLOUD_DRIVE_QUOTA_BYTES` 配置。旧单文件参数 `MAICHAT_CLOUD_DRIVE_MAX_VIDEO_BYTES`
不再生效。Session 附件保留独立的 2 GB/20 MB 策略及原有配额。
图片可附带最长边 320 像素、最多 2,000,000 字节的 JPEG。生成失败时允许只传原件。
数据库事务原子计算已完成文件、未完成上传和清理失败对象的配额。

上传使用 OSS Multipart Upload，单片从 8 MiB 起，若超过 10,000 片则按 MiB 向上调整片长。
同一文件的分片大小在恢复时保持不变。上传会话保留 7 天，每片签名仅保留
5 分钟。签名包含该片固定 `Content-Length` 与 `Content-MD5`，客户端只上传已签名
片号；完成时账号服务从 OSS 重新列出所有分片，核对片号、大小与 ETag，再要求素材服务
完成组装并 HEAD 核对最终对象。客户端不传可作为事实来源的 ETag 清单。
内部完成请求的 JSON 预算为 1 MiB，
公开元数据请求的 4 KiB 上限不变。关联 JPEG 是同一媒体行的隐藏资源，服务端为它生成
同账号 `cloud-drive/` 前缀下的另一随机 `.jpg` 对象键，原图与 JPEG 字节一起预留容量。
客户端先完成 JPEG，再处理原文件；两者都经 HEAD 核对后才把原文件列为 ready。
JPEG 不作为第二条可见云盘项目；缩略图接口直接签发 JPEG 的私有 GET 链接。取消、删除、
账号注销会隐藏云盘文件并尝试 abort/delete，失败留在 `cleanup_pending`，每小时重试。
若 OSS 正在组装分片，删除后会保留 24 小时清理租约和配额占用，期间重复
HEAD 核验，防止迟到的 Complete 再生成未登记对象。
清理还通过仅限内部调用的签名服务按账号与**精确对象键**分页列举未完成
Multipart，逐个中止并重新列举确认已空；若初始化响应丢失，也能找回该键的
upload ID。只有原文件及关联 JPEG 的 HEAD 都不存在、两个精确对象键的未完成 Multipart
列表都为空、24 小时保护期
（如适用）已结束，且清理版本号未被并发更新时，才删除该文件的数据库元数据
并释放预留容量。OSS 核验失败则保留待清理记录和容量，每小时重试。
对旧版已经标为 `deleted, cleanup_pending=0` 的行，后台也分批重新核对同一组
OSS 事实；核对成功可直接删除元数据，不重新占用用户容量。若核对失败或删除距今
不足 24 小时，会先恢复待清理状态和容量预留。账号注销只有在该账号的云盘
元数据行全部清除后才能完成，避免漏过旧版墓碑。
7 天到期的未完成上传自动进入清理队列。完整接口（均需账号 Bearer）：

| 方法与路径 | 请求与结果 |
|---|---|
| `POST /v1/cloud-drive/videos/uploads` | `{name,size_bytes,content_type,thumbnail_size_bytes?}` → `{video_id,upload_id,media_type,part_size,parts_total,upload_expires_at,quota,thumbnail?}`；`thumbnail` 含 JPEG 的 upload_id/size_bytes/part_size/parts_total，图片和视频共用此上传协议 |
| `POST /v1/cloud-drive/videos/uploads/{id}/parts/{number}/sign` | `{content_md5_base64}` → `{part_number,part_size_bytes,upload_url,upload_headers,expires_in}`；只向 OSS PUT 文件分片 |
| `GET /v1/cloud-drive/videos/uploads/{id}/parts` | OSS 分片事实列表；已完成返回 `status:"ready"`；过期返回 410 |
| `POST /v1/cloud-drive/videos/uploads/{id}/complete` | 空 JSON；服务端核对并组装，返回 `status:"ready"`，可重复调用 |
| `GET /v1/cloud-drive/videos/uploads/{id}/thumbnail/parts` | 关联 JPEG 分片事实；响应与原分片列表一致；完成回包丢失时通过 HEAD 收敛为 ready |
| `POST /v1/cloud-drive/videos/uploads/{id}/thumbnail/parts/1/sign` | 与原分片签名相同的 MD5/长度绑定，只允许片号 1 |
| `POST /v1/cloud-drive/videos/uploads/{id}/thumbnail/complete` | 与原完成响应同形状，ready 表示 JPEG 完成；原文件仍需自己的 complete |
| `DELETE /v1/cloud-drive/videos/uploads/{id}` | 取消上传，执行 OSS abort 与删除；失败返回 202 并重试 |
| `GET /v1/cloud-drive/videos?before=&folder_id=` | 只列出本人已完成文件，50 条游标分页；省略 `folder_id` 列出全部，空字符串只列根目录，UUID 只列该目录直属文件；每项有 `media_type: image|video`、`folder_id: null|UUID`，并包含 `quota` |
| `GET /v1/cloud-drive/videos/{id}/play-link` | 只向所有者签发 60 秒私有原文件读取 URL，并返回 `size_bytes` / `content_type` 供客户端下载前检查空间 |
| `GET /v1/cloud-drive/videos/{id}/thumbnail-link` | 只向所有者签发 60 秒私有 OSS 缩图或第 0 毫秒视频截帧 URL；返回 `thumbnail_url`、`thumbnail_expires_in`、`content_type: image/jpeg` |
| `DELETE /v1/cloud-drive/videos/{id}` | 删除本人文件；失败返回 202 并重试 |
| `PATCH /v1/cloud-drive/videos/{id}` | `{name?,folder_id?:UUID|""}` 重命名或移动本人已完成文件，至少一项；空 `folder_id` 表示根目录，省略则不移动；两项同时提交为一个原子更新，返回完整 ready 文件元数据 |
| `GET /v1/cloud-drive/folders` | 返回 `{folders:[{id,name,parent_id,created_at,updated_at}]}`；当前账号全部目录，`parent_id:null` 表示根目录下的目录 |
| `POST /v1/cloud-drive/folders` | `{name,parent_id?:UUID|""}` 创建目录；省略或空字符串表示放在根目录；返回新目录对象，HTTP 201 |
| `PATCH /v1/cloud-drive/folders/{id}` | `{name?,parent_id?:UUID|""}` 重命名或移动目录，至少一项；返回更新后的目录对象 |
| `DELETE /v1/cloud-drive/folders/{id}` | 仅删除空目录；存在子目录或未删除文件返回 409，不递归删除；成功返回 `{folder_id,status:"deleted"}` |

文件夹由 Agent 工具管理，现有云盘列表仍保持全部文件的扁平展示。每账号最多
1000 个目录；名称最多 240 UTF-8 字节、按 NFC 规范化后同级区分大小写且不可重名，
不接受路径分隔符、控制字符和跨平台非法文件名。创建与移动均验证所有权，
目录不能移入自身或其子孙。目录只组织数据库元数据，既有 OSS 对象键、上传、
签名读取与容量计算不变。账号最终注销会清理目录元数据；这些接口不适用于
独立的会话附件空间。

文件重命名使用完整新文件名，服务端先做 NFC 规范化，再检查 240 UTF-8 字节上限、
控制字符、孤立 Unicode 代理项、首尾空白、路径分隔符和跨平台非法／保留名称。
必须保留原扩展名，字母大小写可以变化，`.jpeg` 改 `.jpg` 也会拒绝；MIME 不得改变。
仅更新文件显示名，文件 ID、OSS key、容量、字节、创建时间和原目录位置不变。
Agent 工具为 `maichat_cloud_drive_rename_media({media_id,name})`，普通客户端复用
同一元数据接口；移动端只由 Agent 提供重命名入口，Desktop 另提供界面入口。

### 创作中心会话附件

`/v1/session-attachments` 复用上表的 Multipart 上传、分片签名、完成、
`{id}/play-link` 与单件删除协议，要求相同账号 Bearer。上传初始化另带
`owner_slot`、`owner_login_session_id`、`session_id`；数据库单独保存
`session_attachments`，OSS 键固定在 `session-attachments/<账号>/`。个人云盘
列表和配额不包含这些附件。会话空间默认每账号 10 GB，可用
`MAICHAT_SESSION_ATTACHMENT_QUOTA_BYTES` 调整；单图片 20 MB，单视频、音频和
普通文件 2 GB。除原云盘图片／视频格式外，还支持 GIF、MP3、M4A、AAC、WAV、
FLAC、OGG；其他安全后缀文件以 `application/octet-stream` 保存。

跨设备同步只传 `attachment_id`，签名读取 URL 有效期最多 60 秒，且不超过附件剩余有效期。
所属设备下载到自己的工作目录后由本机 Agent 处理。登录账号和会话归属均需
核对，绝对本机路径与媒体字节不进入同步服务。删除会话后，所属设备调用
`POST /v1/session-attachments/cleanup-room` 标记该房间的附件，后台按现有清理
队列删除 OSS 对象。账号注销会清理两套空间，未核实附件对象消失前不能完成注销。

### 聊天原件的七天清理

- 个人聊天、群聊和工作站的私有原件共用 `studio-mail/<账号>/<UUID>.bin`。普通消息绑定后沿用七天消息期限，工作站文件沿用所属历史的截止时间。上传后尚未绑定的预留维持一小时。下载签名受实际投递或历史授权的更早截止时间限制。
- Sync 在删除 `maiim_chat_media` 或 `studio_files` 行的同一事务内，把账号与文件 ID 写入 `chat_object_cleanup`。启动时和每分钟处理到期文件，不依赖用户上线。每轮最多取 64 件，最多 4 个并发请求。仅在签名服务确认对象已不存在后出队，超时、拒绝、存储错误或进程重启后等待五分钟租约到期再试。不要手工清空此表。
- 普通 `session-attachments/` 从完成上传起七天到期，旧记录无完成时间时使用创建时间。原件和缩略图到期不再签名，列表不再展示。Auth 启动及每小时复用原有中止分片、删除、HEAD 确认和配额清理流程。已有更短期限的临时图片仍为 24 小时。个人云盘、头像、视频圈及设备本地文件不参与聊天清理。
- 上线前核对两个聊天前缀的私有读写和删除权限。先部署素材签名服务，再部署 Auth 和 Session Sync，包含 `chat-file-cleanup.js`。执行前核对历史数据影响，部署后已超期的旧附件也会进入清理。存储桶规则和历史孤儿对象见[聊天原件生命周期](../oss-media-signer/README.md#聊天原件生命周期)。物理删除是异步的，签名服务故障和任务积压会延迟完成。

本机运行 `node --test chat-file-cleanup.test.js session-attachments.test.js` 可覆盖到期、重启重试、无人登录的启动补扫和个人云盘隔离。

### Remote Session 临时图片

新消息中的图片 part 在首次增量发布时上传一次；用户图片和助手截图共用同一协议，
消息中原有的文字、图片顺序保持稳定。`remoteImage` 包含
`state:pending|ready|failed|expired`；ready 带 `attachment_id`、`owner_login_session_id`、
`room_key`、`name`、`media_type:image`、`content_type`、`size_bytes`、
`retention:temporary` 和 `expires_at`（Unix 毫秒）。Sync 不接收图片路径、签名 URL 或图片字节。
后续文字快照保留同一 part 的图片回执，不能更换对象或延长到期时间。
历史回填和普通查看不触发重新发布。用户显式点击单张图片的重新加载入口时，
查看端才向当前所属设备发送 `prepare_image`；不扫描历史、不调用模型。
`remoteImage.generation` 省略时为旧代 0。Sync 仅允许已结束的 failed/expired 或
服务端确认已过期的 ready 图片，递增一代并先 ACK 当前所属登录绑定的 pending；
未过期 ready、pending 重启、跳代及旧代迟到覆盖均不取得新发布权限。

所属端先发布 pending part，再调用已有 `POST /v1/session-attachments/uploads`，
在原上传字段外传 `purpose:temporary_session_image`、`message_id`、`part_id`。
账号服务要求调用者是指定 `owner_slot` 和 `owner_login_session_id`，并将已鉴权的 Bearer
通过固定 loopback 调用 `POST /v1/session-sync/authorize-attachment`，在 Sync 数据库中核对
同账号、所属 Session、消息和具体 pending 图片 part。控制请求不接受路径、对象键或调用方到期时间。
`MAICHAT_SESSION_SYNC_PORT` 默认为 9102，账号服务与 Sync 进程必须配置一致。
固定 loopback 适配器自行添加 `X-MaiChat-Image-Generation: 1`，只转发已鉴权
Bearer，不转发公网调用者的 capability 标记。Sync 的 create 授权返回
`{ok:true,generation}`，包括代 0 都必须显式给出。固定标记的 HTTP 请求收到旧 Sync
的缺代际 `{ok:true}` 时拒绝任何新分配，不能把未知 pending 解释成代 0。
仅可信进程内普通 API 的既定旧布尔回调仍按代 0 处理。
客户端 upload body 仍不得提交 generation 等服务端字段；共享原生上传/下载的
七字段载荷不增加 generation。新代来自受信 Sync 响应，不能由客户端选择。

临时对象写入独立的 `session-temp-images/<账号>/...`，首次预留起固定 24 小时到期；
Multipart 初始化、完成和读取回执均返回完整 owner/Session/message/part 身份及原始 `expires_at`。
数据库保留小型 `session_image_publications` 身份回执，保证重试、重启及对象清理后
同一代际身份仍不会新建对象。普通会话附件的已完成对象和未完成上传分别采用七天期限。
代 0 原表与原回执不作续期更新；后续代通过增量迁移新增
`session_image_publication_generations`，每个逻辑图片与 generation 唯一，所属登录
作为不可变事实保留。同代初始化幂等，同代过期仍返回 410，不再创建第二个对象；
只有下一代 pending 的受信授权才能预留独立的固定 24 小时对象。Multipart 的
签名、未完成分片查询和完成均重新核对附件映射代与当前授权，旧在途上传不能冒充新代。
已完成上传的原有幂等回执保持可返回。两代际表都沿用原有账号、房间和 OSS 已确认
清理规则；普通对象到期清理不会删除身份回执。
包含临时图片的 `cleanup-room` 还会通过同一 Sync 授权路由的 `operation:cleanup-room`
核对当前所属登录、会话目录与房间消息均已删除；仍存在的房间返回 409，防止清理操作重置发布身份。

查看端调用已有 `{attachment_id}/play-link`，query 必须带
`owner_slot`、`owner_login_session_id`、`session_id`、`message_id`、`part_id`。
账号服务再次核对 Sync 中 exact ready ref；所属设备在线状态不参与已完成对象的读取授权。
短期签名最多 60 秒，并截短到原始对象剩余寿命；到期返回 410、`error_code:image_expired`。
客户端下载图片字节时直连 OSS，共用原生 Network 下载器。完整本地缓存可以继续显示；
无缓存的过期图片显示“图片已过期”，不再请求图片或要求所属设备重传。

每次读取都会检查业务到期，原有启动时与每小时清理任务负责 eventual 物理清理：
逐个中止 exact-key Multipart、删除对象、核验 HEAD 不存在，失败保留清理记录和容量。
现有 revision 与迟到 Complete 的保护期仍适用。到期时间不等于物理删除完成时间。
部署前必须在独立前缀配置 RAM 最小权限与 OSS 完成对象一天过期、未完成 Multipart 一天中止规则；
配置工具见素材签名服务 README，它们必须备份、合并并读回全部规则，不得覆盖无关规则。
OSS 生命周期为异步兜底，仓库代码和本地测试不代表线上规则已启用。

本地临时图片回归：
`node --test session-temp-images.test.js session-temp-image-sync.test.js session-temp-image-integration.test.js`。
测试使用注入时钟、fake OSS 和实际本机 Auth/Sync HTTP，覆盖固定过期、幂等、实际删除事实、
完成跨过到期、两个消息角色、所属端离线及精确消息/part 授权。真实 OSS 和目标客户端需另行验收。
升级须先保留带代际与 capability 校验的新 Sync，再部署新 Auth。新 Sync 对缺失或错误
capability 的代大于 0 create 返回 409，防止热回滚后的旧 Auth 把代际授权压成布尔值
而误建代 0；旧代 0、read 和 cleanup-room 维持原行为。回滚 Auth 时不删除新映射表或
历史回执。新 Auth 遇到回滚后旧 Sync 的缺代际授权也拒绝新分配，只允许已有回执的
幂等返回；这是安全降级，不保证新分配可用。Auth/Sync 应作为配对版本切换，不能
以可信进程内布尔兼容推断任意旧二进制组合都能承载已进入新代的请求。

关联 JPEG 由客户端直接上传 OSS，服务端不保存或转发媒体字节。旧小图片继续使用 OSS
按需缩图（源文件默认上限 20 MB），处理参数纳入 V4 签名；新大图不依赖未知的 OSS
图片处理配额。视频截帧仅支持 H.264/H.265，其他编码应显示占位图。
视频截帧按调用计费，客户端应只为可见文件请求并复用未到期链接。

### M4V 与按配额上传的迁移和回退边界

升级签名服务后再升级账号服务。M4V 使用独立的 `.m4v` 对象键及 `video/x-m4v`，
账号服务启动时在事务中扩展原表的类型检查，并保留目录、分片、缩略图和索引。
回退前先检查是否已有旧程序无法读取的 M4V、较大原件或动态分片任务。


`openStore` 在既有媒体迁移之后追加隐藏 JPEG 对象键、upload ID、字节数、状态和完成
开始时间列；旧行的辅助字节默认 0，原 ID、原 OSS key、在途 8 MiB 分片和 Session 表不变。
上传和清理始终共用原行的租约及 cleanup revision，两个资源清理确认前不释放合计配额。

实际部署须先按现有运维流程备份 SQLite（含一致的 WAL 状态）和服务版本，并准备恢复
记录；不要把旧客户端包或现有已发布 Release 当作已支持新缩略图字段。先部署相配的
签名/Auth 服务和客户端，再开放新上传。这里的文档和测试不代表线上已部署或扩容。
存在 `thumbnail_object_key` 非空行时，不能直接热回滚到不认识辅助对象的旧 Auth：旧清理
程序可能只删除原对象并误释放配额。回退前应停止新上传，保留新版清理能力，先完成这些
行的双对象清理或经验证的迁移，保留新增列；不能只恢复旧数据库快照而忽略 OSS 实际状态。

上线前需独立验收真实 OSS 私有 Bucket、禁用版本控制、分片签名中固定 Content-Length
是否被 OSS 实际执行、重复上传与 HEAD 类型、以及 RAM 最小权限。OSS 官方明确
[PostPolicy 不支持断点续传](https://www.alibabacloud.com/help/en/oss/how-do-i-limit-object-formats-and-sizes-when-i-upload-objects-to-oss)，
因此不能复用视频圈的单次 PUT 或表单上传。还须为 `cloud-drive/` 配置
[自动终止过期未完成 Multipart Upload 的生命周期规则](https://www.alibabacloud.com/help/en/oss/user-guide/multipart-upload)，
覆盖服务在 OSS init 成功但数据库写入前崩溃所产生的孤儿 upload ID。
运营清理脚本须显式加 `--include-cloud-drive`，先预览后执行；会扫描本人已完成对象
和未完成分片。2026-10-25 已在专用私有 Bucket 完成单个 8 MiB 视频的真实
OSS 分片签名、上传、Complete、HEAD、限时 GET 摘要核对及删除；共用 C++ 客户端
完成恰好 2 GB 的暂停、新进程续传、签名 GET SHA-256 对照和删除。限权云盘 RAM
身份无法访问旧素材桶；同键覆盖被拒绝、签名链接过期后被拒绝，临时账号注销清理
已在真实 OSS 验证，以上测试残留均为零。三端真实账号界面与有效视频播放尚未完成，
生产云盘开关保持关闭。
真实验收记录与剩余步骤见
[`docs/testing/maichat-cloud-drive-oss-acceptance.md`](../../docs/testing/maichat-cloud-drive-oss-acceptance.md)。

## 多端 Session 同步服务（开发中）

`session-sync-server.js` 是独立进程，默认只监听 `127.0.0.1:9102`，每次连接
通过本机 `/v1/auth/me` 核验现有 MaiChat Bearer 会话。账号服务的 `auth/me`
增加稳定的 `login_session_id`；访问令牌刷新时该 ID 不变，同名额重新登录时改变。
同步服务持久化同账号设备和 Session 目录，暂存七天已提交的会话展示消息，另存待确认设备消息和不含正文的
去重收据。完整可执行历史仍在创建 Session 的设备，模型请求由该设备直连供应商。
四端共用 C++ Session 连接层，优先使用 QUIC，失败后依次尝试独立 TCP + TLS 和 WSS。iOS
正常模拟器 App 已用本机假 Mac 验证目录、历史、文字与拒绝后的草稿保留；
Android 模拟器完成 JNI/WSS 握手及远端会话界面测试；Mac 和 Windows
完成桌面构建和路由测试。生产 WSS 的账号握手与空 Session 上报已验证，
真实所属设备的四端互控与跨设备媒体仍待验收。

### 自动故障接管与多 IP 节点

部署方式和演练见 [MaiIM 集群操作说明](deploy/maiim-ha/README.md)。集群中各入口通过双向 TLS 接到当前取得写入权的处理节点。独立协调库先持久化变更，再允许投递与确认。主节点故障后由其他候选者接手，旧授权失效。协调库失联时停止接纳，登录服务不可用时无法重新鉴权。现有单机和固定入口模式不会自动开启集群。

### 同账号原生 Session 对等预览（仅隔离测试）

此模式不选举全局 IM 写入者。账号进程额外开一个仅限可信成员的双向 TLS 目录，保存短期登录位置、代次和会话目录字段，不接收指令或聊天正文。宿主所在节点处理输入、操作、收据和去重；同节点直接调用原服务，跨节点按实际请求建立并复用双向认证的 HTTPS 连接。仅接受声明 `maiim_version=1`、`maiim_sync=1`、`maiim_local=1` 的长连接；不提供旧信箱、好友控制、附件鉴权及历史同步接口。

- **不要切换生产流量。** 在 `services/auth` 运行 `node --test --test-name-pattern='peer|handoff|directory recovery' maiim-process-failover.test.js`。使用临时数据库、测试 CA、模拟账号和回环地址；指定 `MAIIM_TEST_BINARY_DIR` 后另测原生 QUIC 跨节点输入和回执。见[初版记录](../../docs/diagnostics/2026-12-19-maiim-peer-preview.md)和[跨节点恢复](../../docs/diagnostics/2026-12-19-maiim-peer-handoff.md)。
- 隔离环境按[原成员配置](deploy/maiim-ha/README.md)设置 `MAIIM_MEMBERS` 和各自的 `MAIIM_CLUSTER_CA`、`MAIIM_CLUSTER_CERT`、`MAIIM_CLUSTER_KEY`。成员之间互验 CA、服务名和成员指纹。目录证书使用独立的服务身份；所有私网端口只接受受信任的运维网络。所有参与进程显式设置 `MAIIM_PEER_PREVIEW=1`。
- 账号进程 `server.js` 设置 `MAIIM_DIRECTORY_PORT`（可选 `MAIIM_DIRECTORY_HOST`，默认回环）。`MAIIM_DIRECTORY_DB` 指向单独的 SQLite 新文件，使用私有目录和受限文件权限。不设则只在内存中保存。重启不会延长 45 秒登记有效期，移除的成员不恢复。只能运行一个目录实例，不支持用复制的库并行授权。
- 每个 `session-sync-server.js` 使用独立的 `MAIIM_PEER_DB` 新文件、`MAIIM_DIRECTORY_URL`（HTTPS）、`MAIIM_NODE_ID` 和 `MAIIM_WORKERS`；复用原 `MAIIM_AUTH_ORIGIN`、`MAIIM_WORKER_HOST`、`MAIIM_WORKER_PORT`、回环入口及传输配置。不能同时设置 `MAIIM_LEDGER_URL`、`MAIIM_LEDGER_DB` 或 `MAICHAT_SESSION_SYNC_DB_PATH`。未设置预览配置时仍按原模式启动。
- 发送设备连 A、宿主连 B 时，B 领取指令后先将不可执行的领取记录写到仍在线的 A，确认后才交给宿主。备份回复不明确时不交付，原请求查询返回 `unknown`。宿主在旧登记有效期内切到 A，且登录、安装和会话身份连续时，可按原请求号查询已同步结果或补交原回执。旧授权不能发新指令。原指令正文和私有工具输出不进领取记录。
- 目录与登录鉴权必须可达，仍逐次校验。只覆盖有对应领取记录的单次迁移；未领取输入、同节点断电、发送端离线、第三节点接管、旧登记过期、目录丢失等没有该保证。不要用新请求号重放结果未知的写入。预览库不能与单机库或协调库互换。删号维护时，停用每个预览节点和目录后，按原 `purge-session-sync-account.js` 流程分别对每个节点库与目录库预检和执行。

#### 多个鉴权和目录入口（隔离演练）

- Session 网关可将单个 `MAIIM_AUTH_ORIGIN` 替换为 `MAIIM_AUTH_ORIGINS`，值为 1 到 8 个不同 HTTPS 源的 JSON 数组。仅本机 127.0.0.1 可用 HTTP。所有入口必须读取同一份最新账号状态。只有鉴权和好友访问检查遇到连接故障、超时、502、503 或 504 才换入口。拒绝、限流、重定向、响应格式错误均不会再问其他入口。此选项不会改写客户端的登录或刷新地址。
- 对等网关可将 `MAIIM_DIRECTORY_URL` 替换为 `MAIIM_DIRECTORY_URLS`，格式相同，仅允许 HTTPS。切换前单独初始化持久目录，查询 `SELECT id FROM maiim_directory_identity WHERE singleton=1`。多个入口时在网关和目录进程设置同一 `MAIIM_DIRECTORY_ID`。该值只用于识别存储，双向 TLS 的校验仍然生效。固定 ID 时文件必须已存在且匹配。旧目录进程需先升级再启用多入口。
- 一次只允许一个进程写目录库。接管前必须确认原进程失去写权限并取得最新数据。复制旧文件会连同 ID 一起复制，ID 本身无法防止并行写入或状态回退。读取目录可自动切换。绑定、续期、更新、下线在响应丢失时返回失败，下一次请求先重新查询，避免重复写入。演练记录见[入口切换及离线补收](../../docs/diagnostics/2026-12-20-maiim-control-failover.md)。

### 登录分配 IP 和第二入口

登录服务支持可选环境变量 `MAIIM_NODES`。下例为文档专用地址，部署前须替换并验证实际入口。

```json
[{"ip":"192.0.2.10","quic":443,"tls":8443,"wss":443,"region":"east"},{"ip":"192.0.2.11","quic":443,"tls":8443,"wss":0,"region":"west"}]
```

- 手机登录、电脑扫码领取和令牌刷新成功后，账号服务返回 `maiim_nodes`。最多配置 128 个入口，每次最多返回 8 个。可选的 `region` 只供服务端在大池中优先覆盖不同地区，取值为 1 至 32 个英文字母、数字、下划线或连字符。尽量保留两个 WSS 入口。账号和设备槽位用于轮换候选起点，设备自行决定连接顺序。省略配置时保持旧响应。端口 0 表示该节点不提供此协议。至少一个节点必须有 WSS 443。
- 直连多个入口时，每台设备在建连前独立测量。支持 QUIC 的设备向每个 UDP 入口间隔 20 毫秒发送 3 个 17 字节探测包。入口只回应随机数和当前连接数占容量的百分比，单进程每秒最多回应 512 次，不创建会话。65 毫秒内没有有效回复时补测 TCP 建连耗时，纯 TCP 或 WSS 候选也会测量。整轮共用 220 毫秒预算。探测不传令牌、设备标识或会话数据，结果只影响排序。按往返时间、抖动、缺失样本、入口占用率和近期建连结果排序，未响应的入口仍可用于回退。设备到入口的耗时不包含入口到写入节点的耗时。
- 账号续期更新候选后，后续建连采用新表。长连接断开后重新评估，刚接入就断开的线路先尝试其他候选。配置代理时不做直连探测。建议先更新 QUIC 网关和固定转发入口，验证探测与握手，再更新登录配置和客户端。旧网关不回复探测时仍可正常登录。
- 新客户端收到有效表后使用数值 IP 连接，不再为 IM 解析账号域名。TLS 仍使用受信主机名做 SNI 和证书校验，WSS 也保留原 Host。先按顺序尝试各节点的 QUIC，再尝试 TCP/TLS，最后使用支持 WSS 的节点。HTTP 代理直接使用 WSS。已连接的会话不因登录续期而主动断开。旧客户端或旧登录服务未提供有效地址表时沿用原路由。
- 第二入口使用 `deploy/maiim-ingress/` 中的 systemd socket 单元。UDP 443 的 Python 进程按客户端地址和端口隔离上游路径，TLS 8443 使用系统 socket 代理。两者由 `/etc/maichat/maiim-ingress.env` 中的 `MAIIM_PRIMARY_IP` 指定唯一上游。入口不持有证书私钥或账号凭据，不解析或存储用户消息。WSS 仍走主节点。
- 先检查新入口公网握手及到主节点的连接，再在登录服务开启配置。下线时先从登录下发表撤销入口，等待现有客户端断开，随后停止对应的 socket 和 service。固定转发模式下的第二入口不提供主节点故障接管。主节点宕机时禁止同时启用两个独立写库。

### MaiIM 传输和弱网处理

直连公网 `ichat.life` 时使用 UDP 443、TCP 8443、WSS 443 的顺序。独立 TCP 端口使用 TLS 1.3、ALPN `maiim/1` 以及相同的证书主机名校验和登录帧，无 HTTP 升级。非标准环境通过 `Configuration.tcpPort` 指定目标端口。代理环境沿用 WSS。独立 TCP 连接预算 800 毫秒，TCP 建连后 TLS 握手预算 3 秒。三条通道复用鉴权、去重和回执，线路切换时不复制未决写入。

在 `session-sync.env` 设置 `MAIIM_TCP_HOST` 与 `MAIIM_TCP_PORT` 开启独立 TCP。证书和私钥可沿用 QUIC 路径，或设置 `MAIIM_TCP_CERT` 与 `MAIIM_TCP_KEY`。公网入口需要单独放通 UDP 443 和 TCP 8443。反向代理的 HTTPS 不会自动转发这两个入口。使用 systemd LoadCredential 时证书轮换后重启服务。`deploy/renew-maiim-tls.sh` 适用于该部署的 Certbot deploy hook，核对域名、有效期、公私钥及当前证书后按需重启。

QUIC 的纠错仅用于 64 至 1450 字节的短头加密数据报，握手沿用标准 QUIC。正常数据报保持原样，两个不同的修复片可重建丢失的数据报。接收方先核对包摘要，再交给 QUIC 校验和去重。默认发 3 个修复片，成功恢复丢包后同方向的返回路径在 10 秒内最多发 8 个。每个对端每秒额外负载上限 24 KiB，单进程网关每秒 512 KiB，超额仅发原包。纠错会增加流量，连续丢包仍可能超时。

可在隔离环境用 `node services/auth/bench/maiim-load.js "$OUT/maiim-quic-client-test" "$OUT/maiim-quic-gateway" 16 100` 验证三条线路，每条线路 16 对客户端各发送 100 条输入。使用本机临时数据库和测试账号，计时到宿主回执通过校验。不要对线上用户会话运行该用例。

### MaiIM 可靠 UDP 入口

直连客户端用 WSS 地址的主机名和端口尝试 QUIC，ALPN 为 `maiim/1`。配置 HTTP 代理或使用备用 TCP 路由时直接走 WSS。QUIC 使用同一 CA、主机名校验和 MaiChat 账号鉴权。仅在握手和证书校验完成后发送凭据，收到服务端登录确认后才通知平台已连接。

- 客户端发起的双向流 0 承载登录、实时操作、回执、目录及实时会话更新。服务端单向流 3 承载大结果分片。保留 MaiIM 二进制协商、分片额度及身份核对。每条记录为 1 字节类型、4 字节大端正文长度、正文。类型 1 到 6 依次为登录、登录确认、文本、二进制、探活和探活响应。
- UDP 首包等待预算 400 毫秒，收到数据后握手另有 2 秒预算。活动连接发出请求后如持续无响应，约 1 秒后探活，再等约 3 秒尝试下一条线路。空闲时约 15 秒探活。失败地址在进程内退避 2 分钟，下次建连时再尝试。健康的 WSS 连接继续使用。连接切换丢弃旧连接写队列，按已有请求编号查询回执。
- 服务默认只开原 WSS 入口。启用 UDP 时在同一 Session 主节点部署 `maiim-quic.js` 和 `maiim-quic-gateway`。子进程处理 TLS 和 QUIC，通过私有 Unix 套接字将每个连接交给现有 Node 服务。两条线路共用一份在线表、鉴权、订阅和收据库。当前网关监听 IPv4，单进程最多保留 512 个已取出的连接，含正在握手的连接。未做容量或公网验收。

从仓库根目录运行 `bash services/auth/scripts/build-maiim-quic.sh "$OPENSSL_BUILD" "$OUT"`。使用目标主机平台编译的仓库 OpenSSL 3.5.9 静态构建目录，须有生成的 include、libssl.a 和 libcrypto.a。开发机传入 `--with-test-client` 可同时构建验证程序，再运行 `node services/auth/bench/maiim-transport.js "$OUT/maiim-quic-client-test" "$OUT/maiim-quic-gateway"`。集成测试只使用回环、临时证书和内存数据库。

部署参数见 `deploy/session-sync.env.example`。网关使用与公网主机名匹配的证书链及私钥。确保运行用户能读取证书文件，外部 UDP 端口与 WSS 端口号一致，将 UDP 流量转发到网关监听地址。现有 Nginx HTTP location 只处理 WSS。证书轮换需要重启网关。撤销 `MAIIM_QUIC_PORT` 并重启服务即可回退到 WSS，保留 Session 数据。线上服务已监听 UDP 443，公网连通性仍待确认。

### WSS 入口

正式 WSS 入口为 `wss://ichat.life/api/v1/session-sync/ws`，握手需要 MaiChat Bearer。
客户端发送 `{id,op,body}`，服务用 `{type:"response",id,status,body}` 应答，
并主动推送 `catalog` 和 `inbox`：

| `op` 或推送 | 用途 |
|---|---|
| `presence` | 当前设备报告安装实例、设备名与本地根 Session 快照；约每 15 秒更新 |
| `catalog` 推送 | 同账号设备和 Session 目录变化时立即推送；`devices` 包含尚无 Session 的设备，45 秒无上报标记离线 |
| `inbox` 推送 | 向当前登录设备投递消息；客户端处理后明确确认 |
| `send` | 给同账号指定设备的指定 Session 送唯一 ID 的操作与执行结果 |
| `session.submit` | 向声明 MaiIM 的同账号原生 Session 提交一条短文本输入 |
| `session.control` | 绑定当前轮次、审批或问题的同账号原生会话操作 |
| `session.invoke` | 向指定设备或会话提交一次有明确类型的操作 |
| `session.resolve` | 所属端按已领取的信封编号回报操作结果 |
| `session.lookup` | 仅查询原操作收据，不触发新执行 |
| `session.commit` | 所属端确认入队、执行控制、拒绝或报告结果未知 |
| `session.query` | 在同一目标和登录范围内查询最多 32 个请求的接收结果 |
| `room.follow` | 订阅会话状态、按设备取离线消息或确认已落盘的消息 |
| `room.live` | 所属设备提交本次变更，向同账号支持收件的安装投递已完成的消息 |
| `history`、`publish`、`room.sync` | 旧客户端兼容接口，新版客户端本地处理翻页，已协商本机记录的连接禁止使用旧接口 |
| `room-delete` | 所属设备删除该 Session 的持久群消息及状态 |
| `ack` | 确认收件，服务随后清理临时正文；收据保留 30 天防重复提交 |
| `reauth` | 连接期间提交新的账号访问令牌；仅同一账号、设备名额和登录代次可原位更新鉴权 |

WebSocket 上的实时操作（`send` 和七个 `session.*` 操作）、`ack`、会话内容读写（`history`、`catalog`、`publish`）
分别按到达顺序处理。不同类别的响应可能交错，客户端按请求 ID 匹配。
`presence`、`reauth`、删除房间和好友操作等待此前的各类请求完成，
执行期间后到请求等待。每个业务请求沿用原有鉴权。

投递表 `sync_envelopes` 的 `publication` 由服务指定。每批最多 8 条，先取最多 2 条
MaiIM 宿主回执（2），再取最多 2 条控制（3），余量给直发（0，含新输入）和会话更新（1）。更新有积压时为其
保留最多 2 条。各类内部按 ID 排序，只标记实际发出的项目。每个目标登录的普通收件箱
上限为 1,000，普通输入最多占用 128 个回执位。控制另有 32 个待取件名额，发送端可再用 32 个回执位。容量用尽时提交返回 429。
该预留只保证队列配额，磁盘写满仍可能导致事务失败。

首次启动会给旧投递表添加默认值为 0 的列，并创建待投递、过期时间与已确认时间索引。
旧记录保留原顺序，保留期内的旧积压仍可能排在新指令之前。部署前应制作数据库一致性备份，
预留建索引空间和重连时间。回退旧程序不需要删除新增列或索引。

新客户端统一使用服务端持久群消息；旧的设备间 `history_request`/`history_page`
协议已移除，服务与各端需要统一升级。每条设备消息的 JSON 载荷最多 64 KiB，
单条持久群消息最多 95 KiB，与客户端既有发布预算一致；请求帧仍最多 96 KiB。
新版客户端所有历史页均从本机 SQLite 读取，超过当前窗口的消息也不会触发网络读取。
旧版 WebSocket 历史响应最多 1 MiB，超出时返回 `413 / HISTORY_RESPONSE_TOO_LARGE`。
大文件另按需分块。`send` 的 200 只表示临时信箱已接收，
客户端仍须等待所属设备的执行确认。带副作用的 `command` 首次取件后不自动重投；
可见事件在确认前可重投。
服务重启后所有设备先显示离线，直到重新上报心跳。

### MaiIM Session 短文本协议 v1

Android、iOS 和 Qt 桌面端均可发送和接收原生会话的普通短文本。复用账号鉴权、WSS 和目录。每个操作使用独立的
WebSocket 请求 `id`，一次用户输入始终使用同一 `request_id`。普通聊天和好友仍由腾讯 IM 负责。
所属设备通过 `presence.maiim_version=1` 登记接收能力，服务为原生会话分配 `session_epoch`。
同一安装和登录重连保持代次。换登录、换安装、撤销能力、目录移除或删除后重建都会终止旧绑定。
所属端同时声明 `maiim_parts=1` 时，目录公开同名能力。查看端可在同一个请求中附带
`quoteMessageId` 和一到十个有序 `attachments`，每项仅含一个小写 UUID 格式的 `attachment_id`。
无正文的图片允许空字符串。上传和授权下载沿用原有附件服务，发送前保存原引用，
不转发本地文件名、路径、下载地址或媒体字节。规范化指纹包含引用和顺序。
目录里没有代次的设备和未声明能力的附件目标保留原输入路径。协商后的外部连接器走会话操作通道。审批、停止和回答按下节单独协商。
已经选定新协议的输入不能在失败时降级重发。

| 步骤 | 必填字段和语义 |
|---|---|
| 查看端提交 `session.submit` | 目标四元组 `to_slot, to_login_session_id, session_id, session_epoch`，另加 `request_id, text`。纯文本正文非空，UTF-8 最多 16 KiB。写入和预留回执位在同一事务中完成，返回 `accepted` |
| 所属端收到 `session.input` | 收件箱提供 `id, from_slot, from_login_session_id, to_login_session_id, session_id, session_epoch`。正文仅有 `request_id, text`，禁止按可执行命令解析附加字段 |
| 所属端提交 `session.commit` | 原信封 ID 作为 `input_id`，带原发起槽位及登录、会话 ID、代次、请求号和 `result`。成功要求 `ok=true` 和正式 `user_message_id`，可带 `turnId`。失败用 `ok=false`，结果不确定时附 `delivery_unknown=true` |
| 查看端收到 `session.receipt` | 直接携带 `request_id, session_epoch, state, result`。无需分片。只有 `received` 且有正式编号才代表宿主已接收。模型任务单独更新。查看端处理后用 `ack` 释放回执位 |
| 查看端查询 `session.query` | 目标四元组加 `request_ids`。按请求顺序返回 `receipts`，未找到或过期未完成返回 `unknown`。查询不触发执行 |

服务从登录态取得账号、槽位和登录编号。相同请求再次提交只返回原状态，换内容或目标返回
409。回执结果和通知与原输入签收一并提交。普通 `ack` 无法签收新输入。
普通输入和通知各有 10 分钟有效期，带附件输入有效期为 2 小时，未签收的通知可重投。正式收据与去重记录自提交保留
30 天，期间按请求清理。撤销时移除待投递正文及可读结果，保留去重标记。宿主首次
取件之后崩溃且未提交结果时，查看端应核对历史，服务不自行重新执行。

iOS 收件时，服务从已鉴权的收件人登录填写 `to_login_session_id`，以便手机在实际入队前
校验登录归属。手机通过原生会话队列调用 Agent 的持久入队操作，直接用返回的正式消息编号
提交回执，无需等待模型完成或历史发布。发送中断后，同一登录重新登记时只重交未确认的结果，
不重放输入。回执在手机内存中最多重试 10 分钟，切换登录、撤销能力或关闭同步时清除。
操作系统终止进程后不能依赖这份内存状态。该功能要求所属设备的 App 能运行和收发消息。

配置与发布沿用 Session Sync 服务。部署须同时携带 `maiim-session.js`、`maiim-actions.js`、`maiim-history.js` 和
`maiim-wire.js`。启动时按需增加 `sync_sessions.receipt_epoch`、`input_parts`、
`maiim_session_receipts` 及 `maiim_room_changes`。删号工具一并清理新表。先升级服务再升级宿主和查看端。
回滚先停新提交，等待未结算输入处理完毕，再回退程序。旧程序不能处理新类型的信封。
本阶段未改动线上服务。

### MaiIM 原生会话控制

Qt、Android 和 iOS 同账号原生 Session 通过 `presence.maiim_controls=1` 和目录同名标志开启控制。
升级顺序为服务、接收端、查看端，建议在同一发布窗口完成。新版查看端对未声明能力的原生会话提示更新。
已启用的宿主拒绝通过旧 `send` 提交这三类控制。外部连接器走下节的操作通道，好友授权通道独立。
服务启动为 `sync_sessions` 增加 `controls`，为收据表增加 `operation`、`target_id` 和查询索引，旧输入收据继续有效。

`session.control` 使用与输入相同的目标四元组和稳定 `request_id`，仅允许以下字段组合。

| action | target_id | 其他字段 | 执行前检查 |
|---|---|---|---|
| `stop` | 当前任务的 turnId | 无 | 正在运行且仍为原轮次 |
| `permission` | 原申请编号 | `decision` 为 approved、denied 或 approved_for_session | 同一会话仍有此申请，整场授权须明确允许且非自动记忆 |
| `answer` | 原问题编号 | 非空 `text`，最多 16 KiB | 当前问题仍待回答，不能附带媒体 |

服务在接纳和取件时检查目标。30 秒内未取件的控制失效，原编号只可查询，用户可对仍有效的目标重新操作。
取件后保留 10 分钟提交结果，断线期间不重发控制。相同编号不同内容或多设备争抢同一目标返回 409。
普通信箱 ACK 不能签收控制。宿主执行时再次核对业务目标，使用 `session.commit` 返回
`result.ok`、`result.action` 和 `result.target_id`。回答成功还须带匹配的 `question_id`。
只有匹配的 `applied` 表示操作已执行。提交响应 `accepted` 仅说明进入信箱。失败或不确定时保留
`rejected` 或 `unknown`。查看端沿用 `session.receipt` 和 `session.query`，禁止把控制变为模型输入。
[本地验收记录](../../docs/diagnostics/2026-12-18-maiim-controls.md)

### MaiIM 设备和会话操作

服务启动为 `sync_devices` 和 `sync_sessions` 增加 `invoke_epoch` 列。部署顺序为服务、所属端、查看端。
Qt、Android 和 iOS 以 `presence.maiim_version=1` 和 `maiim_actions=1` 声明能力。已升级设备在目录的设备项和会话项分别提供操作代次。
两端启用后，通过 `session.invoke` 提交以下操作，同类操作不能改用 `send` 重发。没有协商能力的旧目标仍使用原路径。
原生普通输入、停止、审批和回答继续走各自的 MaiIM 专用通道。好友授权和腾讯 IM 的消息路径保持独立。

| 操作 | 目标和代次 |
|---|---|
| `session_create` | `session_lifecycle` 和设备代次。允许首个会话，连接器指定 `backend=host-codex` 或 `backend=host-antigravity` |
| `session_delete`、`session_set_workspace` | `session_lifecycle`、`target_session_id` 和原目标会话的代次 |
| `rename`、`get_session`、`set_model` | 原生会话。模型资格、推理选项和忙闲限制由所属端校验 |
| `steer`、`get_tool_detail`、`prepare_image` | 会话代次，补充输入绑定轮次，详情按消息、部件、字段与字节范围读取 |
| `session_task_list/get/create/update/cancel` | 原生会话。使用对应的任务字段和修订号，仍由现有任务核心处理 |
| `agent_command`、`connector_command` | 各自的原生或外部会话。外部连接器的输入和控制仍由所属电脑核对共享授权、在线发起者及原任务 |

每次请求提供 `to_slot`、`to_login_session_id`、`session_id`、`invoke_epoch`、`request_id` 和结构化 `operation`。
操作内若含 `requestId`，必须与外层业务编号一致。操作名和参数按白名单处理。相同编号更换内容或目标返回 409。
`accepted` 仅表示接纳。宿主领取后以 `input_id`、`request_id`、`invoke_epoch` 和 `result` 提交结果。
服务从原始收据确定收件人，原子签收并发送 `session.result`。删除时只有已被原宿主领取的删除可在移除目录后交回结果。
重连使用 `session.lookup` 查询原路由和编号，禁止自动重放命令。新登录不能继承旧请求。宿主进程在领取后退出时可能需要人工核对。

工具正文、连接器输出、配置详情只保存在有期限的通知中，签收后不可通过查询重新获取。长期收据保留去重摘要和必要编号。
过期的读取需要新的读取编号，不能从摘要伪造完整结果。大结果由共用 C++ 工作线程在 UTF-8 边界拆成不超过 32 KiB 的片段，
复用同一请求 ID 和 `session.resolve`。每个连接至多组装一条，完整请求不超过 800 KiB，结果上限 792 KiB。
只有完整且编号一致的请求才能提交，连接中断即丢弃半包。协商后的大结果回程复用历史分块的确认窗口。
[实现和验收边界](../../docs/diagnostics/2026-12-18-maiim-actions.md)

### 同账号会话与工作站事件校验

设备登记中的 `maiim_version` 描述输入与投递能力。应用事件的版本由 `conversation.ns` 和 `conversation.v` 表达，软件版本号不参与路由。参见[公开事件规范](../../MaiChat/Conversation/WIRE.md)。

同账号的实时发布、历史发布和恢复页在写入或转发前校验整批消息。发布携带活动头或者任一行带事件头时，每一行都需要匹配本房间、消息、角色和轮次。工具摘要需要保留调用的实际状态。长文本用逻辑消息 ID，外层分片下标从 0 起算，事件头中的序号从 1 起算。当前轮的活动可以与上一轮的明确结果同时到达，结果按自己的轮次归属。工作站复用相同的身份校验，再比对公开步骤的序号、类型和分片。字段冲突时返回 400，整批不投递。

这项检查约束声明的应用事件。基础会话行没有声明事件头时仍按同账号接口的字段检查，不根据连接成功判断对端是否支持完整的公开步骤。部署 `session-sync-service.js` 和 `studio-maiim.js` 时需同时带上 `maiim-conversation.js`。在本目录执行 `node --test maiim-live.test.js studio.test.js` 可验证两条路径。

### 工作站文件变更卡片（FC1）

每个文件对应一个 `maistudio.session` v1 的 `progress` 步骤，使用 `messageVersion:1`，只含一个 `kind:"tool"`、`tool:"fileChange"` 的部件。步骤和部件共用 64 位小写十六进制 ID。部件的 `file` 只包含以下摘要。

- `path` 和可选的 `oldPath` 是项目相对路径，以斜线分隔，单个路径最多 1024 个 UTF-8 字节。禁止空段、点段、上级目录、反斜线、冒号和控制字符。路径仅作展示，不能作为读取依据。
- `action` 可取 `add`、`delete`、`update` 或 `rename`。`additions` 和 `deletions` 均为非负安全整数。

手机任务须匹配同账号、设备、授权和会话下已接收的输入，卡片同时进入实时队列和历史。工作站直接发起的 `desktop-<uuid>` 轮次沿用桌面文字的历史通道。各端用 `history` 携带 `chat_version:1` 和 `after` 增量读取。重复发送同一帧复用收据。历史保留期限与同轮文字相同。

仅 `state:"completed"` 的卡片触发预取。工作站以 `poll` 携带 `detail_version:1` 领取只读请求，以 `detail-reply` 返回 `detail:{content,truncated}`，其 JSON 编码最多 30000 个 UTF-8 字节。`content` 是新增或删除文件的原文，修改或重命名时为 unified diff。`truncated` 表示是否有截断。缺失时回复 `detail:null`，不存空值，允许重试。

查询 `detail` 使用 `device/grant/session/turn/item`，服务端检查当前授权及已登记的卡片。首份有效快照写入历史行，历史中的 `detail` 与单项查询都包含 `ok:true`、五个定位字段、正文和截断标记。普通历史、批量历史及近期预览在当前授权有效且已有 FC1 快照时直接带回正文。实时进度仍只发摘要。iOS 和 Qt 对实时到达或历史末页最近 20 条中新收到的已完成文件卡片，在缺正文时提前按原键读取。尚未归档、旧记录或预取失败时可以展开重试。命令的 `command/output`、未携带 `file` 的旧工具及普通 IM 文件维持原流程。

### 按登录设备投递消息和补收离线记录

客户端通过 `presence` 协商 `maiim_sync=1` 和 `maiim_local=1`。保留目录、心跳和账号鉴权。
先升级服务，再升级两端客户端。保留默认增量协商，关闭 `MAIIM_INCREMENTAL` 会影响新版实时转发。
`MAIIM_BINARY=0` 可独立关闭二进制帧。原生和外部连接器继续使用各自的权限校验。

- 设备登录后通过 `presence` 请求 `maiim_resume=1`、`maiim_mailbox=1`、`maiim_all_rooms=1`。服务确认后，从本次登记起接收同账号其他设备提交的普通和连接器会话消息，无须先点开会话。设备离线期间新建的会话也适用。旧服务或跨节点直连模式未确认该能力时，新客户端分批订阅目录中可见会话，此时尚未订阅的离线新会话不保证补收。
- 已完成的用户、助手消息及删除标记进入每台设备的独立信箱，沿用 7 天有效期。断线后用同一账号和安装重新登记，目录的 `pending_mail` 提示客户端分批接收。本机 SQLite 写入成功后按版本确认，实际查看时才清除未读。未完成的流式状态、审批和控制指令不进入离线消息。设备确认仅清除本安装的待投递版本。
- 宿主只发送实际变更，不在上线、心跳或重连时扫描旧页并上传。宿主自身执行任务的上下文继续留在宿主。工具详情等明确的单项操作仍按需请求。好友聊天不变。
- 查看端用本机持久目录内的 SQLite，按服务地址、认证账号、本机安装、所属设备及会话代次隔离。消息 ID 去重，流式更新覆盖原行。重新登录同一账号可打开原安装的记录。目录和订阅仍需联网。换设备或清空本地数据后，可补齐同账号、同宿主登录和会话代次内仍有效的展示消息。
- 创作中心和连接器在首次订阅时用 `room.follow` 携带 `mailbox=1, history=1`。服务用 `maiim_pending` 的独立历史记录保存已提交的用户与助手消息，七天从首次发布起算。编辑不续期，删除移除对应历史。历史页按消息 ID 续取，每页最多 20 条，客户端用 `historyAfter` 请求下一页，收到 `historyDone` 后记住进度。已在该安装信箱中的消息仍走正常投递。补历史只填缺失行，不计未读，不推送，不重新执行任务。过期附件仍受单独的访问期限限制。升级前没有留存的消息无法补回。
- 支持本地输入缓存的客户端协商 `local_inputs=1`。服务核对宿主确认、提交连接、会话代次、消息 ID、正文和有序附件 ID，匹配时仅向原连接发送带 `inputRefs` 的正式消息结构。其他设备、内容修改、断线补收和旧客户端仍收到完整消息。缓存缺失时从信箱取完整版本，避免再次执行输入。
- 创作中心、连接器和 MaiStudio 共用 `maiim-push.js` 的 APNs 调度。仅最终答复参与提醒，留出 3 秒等待前台确认，按设备优先发送最早待通知的会话，每轮至多 16 个令牌。失败后保留 60 秒重试间隔，410 清除对应注册。工作站的授权和各登录已通知标记由 `maiim-studio-push.js` 处理。普通 IM 推送独立。
- 实时转发不写入 `sync_room_messages`、`maiim_room_changes` 或历史广播队列。服务继续保留必要的设备目录、待交付输入、控制目标 ID、收据和图片访问授权。宿主确认后清除临时输入正文。新增 `maiim_image_grants` 只保存图片授权元数据，随会话或账号清理。历史库原有记录不批量删除。仍运行旧协议的设备需同步升级。
- 旧版网页或工具直接调用旧接口的行为不变。新版客户端不在旧服务上自动回退到历史同步。验证命令见 `docs/diagnostics/2026-12-18-maiim-local-history.md`。

### 二进制分帧和接入节点

客户端在上述协商中另行请求 `maiim_wire=1`。首帧保持文本格式。每个二进制帧头按网络字节序依次为
版本 1（1 字节）、类别（1 字节）、操作（2 字节）、后续字节数（4 字节）。
操作 1 到 6 分别对应提交、确认、查询、房间同步、心跳和控制。7、8、9 对应 invoke、resolve、lookup。类别 1 和 2 是 UTF-8 JSON 请求和结果。
类别 3 和 4 表示数据片和最后片，头后 4 字节为本连接的片序号，之后是原响应的连续字节。
类别 5 仅带同一序号。完整响应最多 1 MiB，收到匹配确认才发下一片。起始 3 KiB，按反馈在
1 至 32 KiB 之间调整。其他通道沿用文本，未协商、长度或序号错误时终止连接。

主节点 A 是唯一写入者。另有仅用于 WSS 实验的可选入口，以 `node maiim-edge.js` 启动，仅绑定回环接口（默认 9103），
外层须提供 WSS。配置 `MAIIM_PRIMARY_WSS` 为 A 的专用 WSS 地址，路径固定为 `/v1/session-sync/ws`。
`MAIIM_PRIMARY_CA`、`MAIIM_EDGE_CERT`、`MAIIM_EDGE_KEY` 只接受文件路径。A 的上游入口必须验证节点证书。
B 等待 A 验证用户并建立连接，再完成客户端握手。B 没有数据库，不重放断线请求。切换入口交由部署路由，
需先确认原写入者已隔离。不能把两个独立写入库放在负载均衡后。

在 A 上用 `node maiim-backup.js "$SOURCE" "$NEW_SNAPSHOT"` 生成新文件并检查完整性。
恢复时用同一命令把已验证的快照复制到另一个不存在的路径，隔离旧写入者后再切换配置。
禁止覆盖活动数据库。备份须按线上数据保护要求独立保管。回环演练与实验入口见
[验收记录](../../docs/diagnostics/2026-12-18-maiim-session-sync.md)。

### 其余远端操作

原路径的普通远端输入使用 `action:"prompt"`、稳定 `requestId`、`text` 和可选
`attachments` / `quoteMessageId`，不携带观察端猜测的 `turnId`。发送端将点击快照
持久保存后即可清空当前输入栏；信箱接收回执只标记“已发出”，并释放发送通道，
后续消息不等待前一条所属端回执或模型结束。服务不按 `busy` 阻挡这些消息，也不执行模型。
所属端通过普通 C++ `MaiEnqueuePrompt` 先落库再返回独立的
`result:{ok:true,user_message_id:"…"}`；这是持久接收确认，不是执行完成。
同 Session 中相同 `requestId` 和内容只落一条用户消息；内容变化明确拒绝。
未知送达可换新的信箱消息 ID 重试，但保留原 `requestId` 与附件引用/导入路径。
回执可以乱序到达，只结算对应输入，不能覆盖正在编辑的新稿或释放另一条附件任务。
队列在完整工具批次之后或当前轮次结束后消费；Stop 暂停后续输入而保留内容，
下次主动发送/原编号重试才恢复；进程重启后也不自动发起付费模型调用。
有界队列已满、导入失败或所属端尚未升级时保留可恢复的输入，并显示未受理/待确认。
SQLite 所属端输入收据随会话历史保存；显式清空/删除历史会结束这一去重范围。

旧端当前任务补充使用 `send` 的 `action:"steer"`，包含原 `turnId`、稳定 `requestId`、
`text` 和可选 `attachments` / `quoteMessageId`。`presence`、`publish`、`history`
和 Session 目录携带 `busy` 与 `turnId`；旧客户端缺少编号时不能猜测当前任务。
所属设备通过共用 Agent 核心校验原轮次，在完整工具批次结束后消费补充；已经停止、
收尾或结束的任务明确拒绝，不回退为新任务。成功回执必须含
`result:{ok:true,user_message_id:"…"}`，客户端用该编号结算原补充。
投递回执丢失可使用新的信箱消息 ID 重发，但复用原 `requestId` 与相同内容；
核心按 Session/轮次/操作编号在运行时有界去重。携带附件的重试应复用原附件引用和
所属设备的导入路径。服务仅转送这些控制字段，不调模型或代转模型字节。
本协议需要同步服务与所属端统一升级；服务数据库会自动增加空默认值的 `turn_id` 列，
现有历史不变。本次仅本地验证，生产部署须单独执行。

问题回答到达宿主后按 `action:"answer"`、捕获的 `id` 和 `text` 调用现有核心，确认成功后返回
`result:{ok:true,question_id:"…"}`。回答不新增模型 User 消息；客户端把已有 question 工具的
input/options 与完成后的 output 显示为普通问答，不能要求或伪造 `user_message_id`。

`publish` / `history` / 分块状态事件另带 `questionMessages`，表示所选根会话的后代问答显示投影。
该数组最多 64 项、JSON 总大小最多 48 KiB；各项保留真实 `id`、`sessionId`、
`questionProjection:true`、`role:"assistant"` 和仅含 question 工具的 `parts`（input/output/error/state）。
它与根会话 `messages` 独立保存到 room state，不进入正式消息分页，也不改变 before/cursor。
所属设备在集合改变时完整发布新数组；旧客户端缺省该字段表示空集合。数据库自动添加
`question_messages TEXT NOT NULL DEFAULT '[]'`，旧 room state 默认为空，服务重启后仍可重放。
上线需先升级同步服务，再升级各端；本次代码验证不等于线上已部署。

未升级的旧端创建、删除和切换 Session Workspace 复用 `send` 的设备信箱。客户端在 `catalog.devices`
选择在线的所属设备，使用其 `device_slot` 与 `login_session_id` 作为 `to_slot`
和 `to_login_session_id`。三种命令都使用保留的
`session_id:"session_lifecycle"`；创建不要求目标设备已经有 Session：

```json
{"to_slot":"mac","to_login_session_id":"mac-login","client_message_id":"create-1","session_id":"session_lifecycle","kind":"command","payload":{"action":"session_create"}}
{"to_slot":"mac","to_login_session_id":"mac-login","client_message_id":"delete-1","session_id":"session_lifecycle","kind":"command","payload":{"action":"session_delete","target_session_id":"ses_123"}}
{"to_slot":"mac","to_login_session_id":"mac-login","client_message_id":"workspace-1","session_id":"session_lifecycle","kind":"command","payload":{"action":"session_set_workspace","target_session_id":"ses_123","workspace_path":"/Users/example/project"}}
```

创建时可选传 `workspace_path`，必须是绝对路径；省略则由所属设备使用默认
Workspace。切换 Workspace 时必须指定已存在 Session 的 ID 和绝对路径。
服务端只检查路径格式及目标 Session 目录；所属设备检查目录真实存在且可用、
当前 Session 是否忙碌，然后在本地执行。所属设备完成创建、删除或切换后上报 `presence`
刷新目录，并以同一保留 Session ID 返回执行结果；结果和目录刷新无固定先后：

```json
{"to_slot":"ios_phone","to_login_session_id":"phone-login","client_message_id":"create-result-1","session_id":"session_lifecycle","kind":"event","payload":{"type":"command_result","command_id":"create-1","result":{"ok":true,"session_id":"ses_123"}}}
```

失败结果使用 `result:{"ok":false,"error":"原因"}`。服务端只接受同账号、
在线、当前登录代次的目标；删除与切换命令要求目标 Session 已在所属设备目录中；
结果必须对应原命令 ID 与发送双方。`send` 返回 200 仅表示已投递到信箱，
不能当作本地创建、删除或切换成功。若目标已离线或命令已投递却没有结果，客户端
应显示未确认状态并刷新目录，不得自动重发带副作用的命令。

见 [完整产品流程与验收边界](../../docs/design/maichat-multidevice-session-sync-20261019.md)。
部署时在同一 ECS 上为 `maichatsync` 创建独立的可写目录
`/var/lib/maichat-session-sync`，安装同目录提供的 systemd、Nginx 与环境文件示例；
先更新账号服务，再启动同步服务。`/health` 仅表示进程可响应，不代表有在线设备。

## 当前接口

| 方法与路径 | 功能 |
|---|---|
| `POST /v1/auth/sms/challenge` | `{phone,purpose?,age_confirmed_14_plus:true}`；发送验证码，返回挑战 ID；`purpose` 为 `login`、`reset` 或 `social_bind` |
| `POST /v1/auth/sms/verify` | `{phone,challenge_id,code,age_confirmed_14_plus:true,device_slot,device_platform?}`；首次验证手机号自动创建账号，返回会话 |
| `POST /v1/auth/password/login` | `{account_id,password,age_confirmed_14_plus:true,device_slot,device_platform?}`；用 MaiChat ID 在手机、平板或桌面登录。手机号登录使用 `{phone,password,...}`。兼容旧桌面端将手机号填入 `account_id` 的请求，两种写法共用限流计数 |
| `POST /v1/auth/password/set` | Bearer 会话 + `{new_password}`；近期登录后设置/修改密码 |
| `POST /v1/auth/password/reset` | `{phone,challenge_id,code,new_password,age_confirmed_14_plus:true,device_slot,device_platform?}`；短信验证后重置密码并撤销旧会话 |
| `POST /v1/auth/social/wechat/login` | `{code,device_slot,device_platform?,age_confirmed_14_plus:true}`；服务端向微信兑换 code；已绑定返回会话，未绑定返回 202 手机绑定票据 |
| `POST /v1/auth/social/qq/login` | `{access_token,device_slot,device_platform?,age_confirmed_14_plus:true}`；服务端向 QQ 验证 SDK token 和 AppID；已绑定返回会话，未绑定返回 202 手机绑定票据 |
| `POST /v1/auth/social/bind` | `{binding_token,phone,challenge_id,code,age_confirmed_14_plus:true}`；消费 `social_bind` 短信码，将已验证的社交身份绑定到该手机号账号并返回会话 |
| `POST /v1/auth/refresh` | `{refresh_token, request_id?}`，轮换访问令牌与刷新令牌，成功后重置 90 天有效期 |
| `POST /v1/auth/logout` | Bearer 会话；撤销当前会话 |
| `GET /v1/auth/me` | Bearer 会话；查询当前账号与脱敏手机号 |
| `POST /v1/auth/profile` | 有效 Bearer 会话，传 `{nickname}`；设置自己的 MaiChat 昵称，空字符串清空。最多 40 个 Unicode 字符且不超过 120 字节；结果排队同步到腾讯 IM。 |
| `POST /v1/auth/desktop/request` | 桌面端提交 `{platform:"mac"或"windows",code_challenge}`，返回 `request_id`、`qr_uri`、`qr_png_base64`、`display_code`、`expires_in:120` |
| `GET /v1/auth/desktop/request/{request_id}` | 有效移动端 Bearer；首次查询把 `pending` 标记为 `scanned`，返回 `{platform,display_code,status,expires_in}` |
| `POST /v1/auth/desktop/approve` | 有效移动端 Bearer + `{request_id}`；确认展示码后批准桌面登录 |
| `POST /v1/auth/desktop/deny` | 有效移动端 Bearer + `{request_id}`；拒绝桌面登录 |
| `POST /v1/auth/desktop/cancel` | 桌面端提交 `{request_id,verifier}`；更换二维码或关闭登录时取消请求，也可撤销响应丢失时已领取的会话 |
| `POST /v1/auth/desktop/claim` | 桌面端提交 `{request_id,verifier}`；等待批准返回 202，批准后一次性返回会话 |
| `GET /v1/im/credential` | Bearer 会话；只为当前账号签发 Tencent UserSig |
| `GET /v1/model/seedance-credential` | 有效 Bearer 会话；返回 5 分钟、限定 Seedance 与 Seedream 的临时方舟 Key；路径保留旧名称兼容 App |
| `GET /v1/model/bailian-credential` | 有效 Bearer 会话；返回 5 分钟百炼临时 Key 和万相 Workspace ID，供万相与百炼可灵共用 |
| `GET /v1/model/api-keys` | 有效 Bearer 会话；返回 GLM、DeepSeek、MiniMax、OpenRouter、OpenAI Key，客户端直接调用供应商 |
| `GET /v1/media/authorize` | 有效 Bearer 会话；供素材服务核验该账号可否登记素材或取得 OSS 上传签名，不返回密钥 |
| `POST /v1/asr/credential` | 有效 Bearer 会话且空 JSON 请求体；返回 `{app_id,secret_id,secret_key,token,expires_at}`，其中 `app_id` 为数字字符串，凭据仅允许实时识别，30 分钟有效。两端登录后预取并仅在内存缓存；未配置、上游失败或无效凭据返回 503，无效会话返回 401；每账号每分钟最多 10 次。 |
| `POST /v1/asr/aliyun-credential` | 有效 Bearer 会话且空 JSON 请求体；返回 `{app_key,token,expires_at}`，iOS 使用 NLS Token 直接访问阿里云。到期时间沿用供应商 `ExpireTime`；配置缺失或上游异常为 503，与腾讯接口共用每账号每分钟 10 次额度。 |
| `GET /v1/friend/my-qr` | 有效 Bearer 会话；将 MaiChat `account_id` 编入好友二维码，不含手机号或凭据。 |
| `POST /v1/friends/resolve` | 有效 Bearer 会话，传 `{account}`（MaiChat ID 或精确手机号）；返回 MaiChat `account_id`、昵称与当前 `im_user_id`；每账号每小时最多 20 次。 |
| `POST /v1/friends/requests` | 有效 Bearer 会话，传 `{account}`；创建待确认的 MaiChat 好友申请，同一发起人每小时最多 20 次。 |
| `GET /v1/friends/requests` | 有效 Bearer 会话；返回待处理的 `incoming` 与 `outgoing`。 |
| `POST /v1/friends/requests/{id}/accept`、`/reject` | 接收方同意或拒绝申请；同意后 MaiChat 关系立即生效，腾讯 IM 同步排队。 |
| `GET /v1/friends` | 有效 Bearer 会话；返回 MaiChat 已接受好友的账号、昵称及当前 IM 映射，不从腾讯列表构建。 |
| `POST /v1/friends/remove` | 有效 Bearer 会话，传 `{account}`；删除 MaiChat 好友关系，异步删除腾讯双向关系。聊天历史不删除。 |
| `POST /v1/friend/resolve` | 旧客户端过渡接口，仅按手机号返回 IM ID；新客户端不得使用。 |

接口经 Nginx 对外使用 `/api/v1/...`；服务内部路由仍为 `/v1/...`。

## 注销与举报运营处理

已登录用户通过 `GET /v1/auth/account/deletion/options` 查看确认方式，使用
`POST /v1/auth/account/deletion/challenge` 获取手机号验证码（有手机号时），再以
`POST /v1/auth/account/deletion` 提交账号 ID 和密码或验证码。提交成功立即停用账号、
撤销账号服务会话，返回申请编号和收据令牌；无需登录的
`POST /v1/auth/account/deletion/status` 使用两者查询处理状态。处理期限为 30 天。
已登录用户使用 `POST /v1/safety/reports` 举报账号或消息，并可用
`GET /v1/safety/reports` 查看自己提交的举报。仅经 SSH 转发访问的管理页列出待处理
注销与举报，管理员在核查后填写举报处理结果。**管理页没有自动通知**，运营人员需
每天检查待处理项及到期时间。

注销申请的后台清理是人工核查流程，不因 HTTP 返回 `202` 而自动完成：

1. 在服务端加载账号服务环境，执行 `node complete-account-deletion.js --list`，
   根据申请编号核对当前账号。先备份账号库与设备同步库。
2. 分别对同一申请编号运行 `node purge-tencent-account.js <申请编号>` 和
   `node purge-session-sync-account.js <申请编号>` 预检；核对后用各自的
   `--execute <申请编号>` 执行。后者还需要设备同步库路径环境变量，并清理
   该账号的 Session 群消息和权限状态持久记录。
3. 在素材服务环境中对该 MaiChat ID 运行 `node purge-account-assets.js <账号>`
   预检，再用 `--execute <账号> <同一账号>` 清理本服务能归属的 OSS 对象。旧版未带
   账号前缀的对象无法靠此脚本识别，必须结合申请人的素材记录人工核查；Ark
   私有素材及已发送给其他用户的内容也须逐项核查。
4. 将腾讯 IM、设备同步、OSS 与 Ark、共享内容四项结果和操作人记录到权限为
   `0600` 的证据 JSON，确认各项完成后执行
   `node complete-account-deletion.js --complete <申请编号> <证据文件>`。完成前不得
   填写未核实的证据。最后通过收据查询接口回读 `completed`。

以上脚本均为服务端操作入口；普通 App 不直接调用清理命令。未清理完毕的申请保留
`pending`，不得仅为满足期限而标记完成。相关测试账号也遵循同一流程。

## 好友关系主记录与旧镜像导入

`friend_requests` 和 `friendships` 是 MaiChat 的申请及好友主记录，好友以用户内部主键关联；
对外使用短 `account_id`。接受或删除时写入 `friend_im_sync`，服务端每 5 秒把期望状态
通过管理员 REST API 同步到腾讯 IM；失败保留队列并重试。腾讯 IM 是当前通信服务的
关系投影，客户端通讯录以 MaiChat 列表为准。旧用户的内部 UUID 保留为数据库关联键，
迁移时为其补发短 `account_id`，现有会话与手机号绑定不改；新用户内部键和短账号相同。

上线前先运行旧只读镜像 `friend-mirror.js --run`，再用
`node import-friend-mirror.js --dry-run` 查看互为好友的关系数；备份数据库后运行
`node import-friend-mirror.js --run` 一次性导入互为好友的已注册账号。单向关系不会
自动升级为双向好友。导入后停用旧的 `maichat-friend-mirror.timer`，后续不再让腾讯列表
覆盖 MaiChat 主记录。导入有不可重复标记，删除好友后不会从旧镜像重新出现。

## 昵称主记录

`users.nickname` 是可空的 MaiChat 账号资料；未设置时 App 展示 MaiChat ID。登录、刷新、
`auth/me` 与好友接口读同一列。用户修改或清空昵称时先原子保存 MaiChat 账号库，再写入
`profile_im_sync`；服务端每 5 秒把相同值投影到腾讯 IM 的 `Tag_Profile_IM_Nick`。
失败保留队列重试，写入期间用户再次修改昵称时旧同步结果不能删除新任务。
腾讯 IM 昵称不回写 MaiChat 账号库，也不用于账号身份或好友关系主键。

### 原有镜像的范围

账号服务的 `friend_mirror` 用 MaiChat 内部 `users.id` 记录已注册账号间的有向好友关系，
`friend_mirror_sync` 记录每个账号最近一次成功同步时间和腾讯 IM 好友数量。手机号和
腾讯 IM ID 不进入关系主键。镜像只作为旧数据导入来源，不参与新好友申请、消息发送或权限判断。

`node friend-mirror.js --dry-run` 用现有 IM SDKAppID/密钥生成管理员 UserSig，调用腾讯
`friend_get` 分页读取全量好友，**不写数据库**；`--run` 在每个账号完整拉取成功后
原子替换该账号镜像。单个账号拉取失败会保留该账号上次成功的快照，进程报错供
systemd 监控。只映射账号库中已存在的好友，未注册的外部 IM ID 不写入镜像。
旧定时任务示例见 `deploy/maichat-friend-mirror.service.example` 与 `.timer.example`；
迁移前手动执行一次 `--run` 并核对摘要，迁移后停用 timer。任务只读腾讯 IM，不调用
添加、删除好友接口，不需要修改腾讯控制台的全局回调配置。默认管理员账号为
`administrator`、REST 域名为 `https://console.tim.qq.com`，如应用不在中国区可通过
`MAICHAT_IM_ADMIN_USER`、`MAICHAT_IM_REST_ORIGIN` 覆盖。

## 测试账号管理员界面

在服务器的 `/etc/maichat/auth.env` 设置独立的 `MAICHAT_AUTH_ADMIN_SECRET`（至少 32 字符）
后，服务另外只监听 `127.0.0.1:9101`。管理员通过 SSH 端口转发访问这个本机页面，
用 HTTP Basic 的用户名 `admin` 和该独立密钥登录。页面可填写测试账号的 MaiChat ID 与
密码、查看状态并停用；不显示已保存的密码。测试账号无手机号，内部 ID、对外
`account_id` 和当前腾讯 IM ID 使用管理员填写的同一个值。账号 ID 限 3～32 字符，
首字符小写字母，其余为小写字母、数字、下划线或连字符；密码沿用 15～128 字符的
scrypt 策略。创建前服务端通过腾讯 `account_check` 确认该 IM ID 尚未被其他人占用，
再用 `account_import` 建立 IM 账号；腾讯不可用时拒绝创建，不接管已有 IM ID。
页面不经 Nginx 对公网提供，创建和停用留 `admin_audit` 记录。

旧版 App 曾在本机缓存尚未接入 MaiChat 账号体系的腾讯 IM 联系人。经账号所有者核实
归属后，可用 `import-cached-test-contacts.js` 一次性将这些 ID 绑定为同名 MaiChat 测试账号，
并建立经核对的 MaiChat 好友关系。迁移文件需逐项列出 `im_user_id` 与预期腾讯状态；
先用 `--dry-run` 对照当前账号库和腾讯 `account_check`，备份数据库后才运行 `--run`。
脚本不会接管已存在的 MaiChat 账号，只对腾讯尚未注册的 ID 执行 `account_import`；
每个迁入账号的昵称为 `测试-{MaiChat ID}`，好友和昵称变更进入原有 IM 同步队列。
迁移密码从 `MAICHAT_IMPORT_PASSWORD` 读取，不作为命令行参数或日志输出。
仅此受控迁移允许 6～128 字符的密码；管理员页面创建新测试号仍要求至少 15 字符。

用户主键和腾讯 IM UserID 与手机号分离，换号不改变 IM 身份。首次登录前如需
沿用旧 IM UserID，必须由管理员**独立核实归属**后在服务器上执行
`MAICHAT_AUTH_DB_PATH=... node bind-legacy.js`，从 stdin 输入
`{"phone":"...","im_user_id":"..."}`。已有客户端可自行生成任意账号的 UserSig，
因此旧客户端登录态不能单独作为旧账号归属证据。一个手机号只能绑定一个旧 IM ID。

## 设备名额与桌面扫码

短信验证、密码登录和密码重置只能申请移动端名额：`ios_phone`、
`android_phone`、`tablet`。平板另需传 `device_platform:"ios"` 或 `"android"`，
两个系统的平板共用一个名额。手机可省略 `device_platform`，服务端会按名额填入
`ios` 或 `android`。同一账号的五个名额（以上三个，加 `mac`、`windows`）
各只保留一个有效会话；新登录会撤销同名额旧会话。登录与刷新响应带顶层
`device_slot`、`device_platform`；被替换的旧会话访问受保护接口或刷新时返回
HTTP 401，`code:"SESSION_REPLACED"`，客户端应退出 IM 并提示设备被替换。
账号主键和 IM UserID 在这些登录方式之间保持不变。

`MAICHAT_AUTH_REQUIRE_DEVICE_SLOT=0`（默认）时，旧版客户端没有传
`device_slot` 仍可取得未分类会话，响应中的两个设备字段为 `null`；未分类会话
不能查询或批准扫码请求。切换为 `1` 并重启服务时，已有未分类会话立即撤销；
其访问和刷新返回 401、`code:"DEVICE_SLOT_REQUIRED"`。新登录不带名额返回
400、同一错误码；缺少有效移动名额的请求不会消耗短信验证码。服务还会拒绝并
撤销切换后从旧进程写入的未分类会话。其他配置值会使服务拒绝启动，避免误以为
约束已开启。业务会话的撤销不会立即断开已建立的腾讯 IM 连接；已更新客户端
收到错误后应主动登出，旧客户端则可能保持 IM 连接直到腾讯侧会话失效。

设备类别由客户端声明，服务端按声明实施名额；HTTP `User-Agent` 不作为
设备证明。桌面程序若恶意自称移动端，仍能调用手机号登录接口。要对不可信
客户端强制“桌面仅扫码”，还需要可信设备证明或等效的设备绑定机制。

桌面端每次生成新的 32 字节随机 `verifier`，计算
`code_challenge = base64url(SHA256(verifier 原始字节))`。`verifier` 仅留在桌面端；
二维码 `qr_uri` 为 `maichat://auth/desktop?request_id=<UUID>`，不包含凭据。
`qr_png_base64` 是二维码 PNG 文件的原始 base64，可直接解码显示。手机扫描后
读取请求详情，向用户展示目标平台和六位 `display_code`；用户核对桌面上的号码
再批准。扫描只标记 `scanned`，不锁定审批账号；最终批准者的账号会归属桌面会话。
桌面端可每两秒调用 `claim`：`pending` 或 `scanned` 返回 202 和对应状态，
拒绝或审批会话已撤销返回
403，请求过期或已兑换返回 410；成功后获得桌面名额对应的会话。请求两分钟
有效、只能兑换一次，同来源 IP 十分钟最多创建十次。只有有效的移动端名额会话
可查询或审批，其他会话返回 403、`code:"MOBILE_SESSION_REQUIRED"`。桌面更换
二维码或关闭登录时，使用同一个 `verifier` 调用 `cancel`；`pending`、`scanned`、
`approved` 均可取消，成功和重复取消都返回 200、`status:"canceled"`。取消后
手机查询与审批、桌面兑换均返回 410。若 `claim` 已提交但成功响应丢失，取消
会撤销该请求确切签发的桌面会话，不影响后来占用同一名额的新会话。桌面端成功
收到并保存会话后不应再取消该请求。升级前已兑换的旧请求没有所签会话 ID，
无法安全撤销，取消会返回 409。

## 微信与 QQ 身份绑定

移动端微信登录提交一次性授权 `code`，服务端使用配置在本机的微信 AppID 和
AppSecret 向微信官方接口兑换；QQ 登录提交 SDK 返回的 `access_token`，服务端
向 QQ 官方 `oauth2.0/me?fmt=json` 查询，并验证返回的 `client_id` 与配置的
QQ AppID 一致。OpenID 只取官方响应，客户端提交的 `openid` 或 `unionid` 不参与
身份判断；数据库只保存带密钥的身份哈希。两个移动平台应使用同一微信移动应用
AppID 和同一 QQ 应用 AppID，避免同一平台账号产生不同应用范围的 OpenID。
社交身份索引依赖 `MAICHAT_AUTH_HMAC_KEY`；轮换此密钥前必须迁移现有身份映射，
否则已绑定的微信、QQ 身份将无法再找到原账号。此密钥需要与账号数据库一同备份。
此 QQ SDK token 核验流程不使用 QQ AppKey；若以后采用 QQ 服务端 code 兑换，
AppKey 必须只保存在服务端。

未绑定身份返回 HTTP 202：`{binding_token,expires_in:600,phone_binding_required:true}`，
此时不创建账号或登录会话。客户端用现有短信接口发码，指定
`purpose:"social_bind"`，再把手机号、挑战 ID、验证码和绑定票据交给
`/v1/auth/social/bind`。短信码和票据均只能使用一次。绑定到已有手机号时复用
其用户主键及腾讯 IM UserID；首次验证新手机号则按现有规则创建账号。一个社交
身份不能改绑到别的账号，同一账号每种社交平台最多绑定一个身份。社交登录
始终要求有效的手机或平板名额，即使旧客户端兼容开关仍为 `0` 也是如此。

未配置微信 AppID/AppSecret 或 QQ AppID 的接口返回 503、
`code:"SOCIAL_PROVIDER_UNAVAILABLE"`，不会接受客户端声称的身份；官方拒绝的
凭据返回 401、`code:"SOCIAL_CREDENTIAL_INVALID"`。账号服务当前只提供后端
接口和移动端的账号绑定流程；微信、QQ 官方 SDK 接入及真实平台联调尚未完成。

微信开放平台创建移动应用时，名称和英文名称可填 `MaiChat`，简介应与实际
聊天、图片及视频创作功能一致。iOS Bundle ID 与 Android 包名均为
`com.kongshang.maichat`。应用官网应是可公开访问、含产品介绍及下载入口的
页面；仓库现有 `services/legal/site/index.html` 主要提供用户协议和隐私政策
入口，若以此页作为官网，提交审核前仍需补齐产品介绍。移动应用图片须按
控制台当前要求由正式应用商店图标制作，
不能以微信图标或临时占位图代替。Android 发布签名 MD5 必须取正式签名证书，
不能填开发调试签名；iOS Universal Link 必须先完成域名关联配置。

## 防护边界

- 所有格式合法的中国大陆手机号都可以申请验证码；原短信号码白名单不再参与发码。
  现有同号、同来源限频仍生效。公开注册时应持续监控短信费用并配置后台配额。
- 当前没有监护人身份及同意核验，因此发码、验证码登录、密码登录和重置密码
  都要求明确传入布尔值 `age_confirmed_14_plus: true`。这是用户自我声明，
  不能当作真实年龄核验或监护人同意。
- 验证码六位、五分钟有效、最多五次输入、只能用一次；同号一分钟内不重发，
  同号每天十次、同出口每天五十次。新验证码成功发出后旧码失效；若短信网关
  对并发请求乱序完成，较早请求不会覆盖较新已送达的验证码。
- 验证码校验记录和失败登录记录在安全追溯窗口后按天清理；失效或撤销的
  会话记录同样按天清理。服务启动时会先补做一次清理。
- 普通用户通过验证手机号创建账号，密码是可选登录方式；管理员可创建无手机号
  的测试账号并填写密码。用户设置和短信重置密码时限 6–32 个 Unicode 码点，建议使用至少 15 个字符的独立长密码。原有长密码仍可登录。管理员创建测试账号仍按 15–128 个字符校验。
  服务端用独立盐与 scrypt 慢哈希保存，App 不保存明文密码。
- 访问令牌有效期为 24 小时，客户端在到期前 10 分钟进入续期窗口。刷新令牌自登录或上次成功轮换起有效 90 天。
  每次有效刷新在同一事务内更换两枚令牌并延长截止时间，保留原登录身份和认证时间。旧登录在原有效期内首次成功续期后自动适用新期限。
  普通请求、失败的刷新和过期令牌不能延长有效期。仅存储令牌哈希。退出、密码重置和
  重放旧刷新令牌会撤销对应会话。客户端应在 Keychain/Keystore/系统凭据库
  保存刷新令牌，访问令牌只在内存使用。
- 先升级所有账号服务，再发布自动重试的客户端。旧服务会把第二次提交旧令牌当作重放。新服务无需迁移数据库或批量修改到期日。
  新客户端为每次轮换生成随机小写 UUID v4 作为 `request_id`，一次轮换的所有重试使用同一编号。服务端只在首次提交后不足 120 秒、
  登录仍有效、旧令牌为紧邻的上一枚且编号一致时返回同一对凭据和剩余有效秒数。重试不延长期限。未传编号的旧客户端仍可正常轮换，
  但不能重复提交。各鉴权入口须共用同一账号库和同一服务密钥。不要记录刷新请求体或响应。详见[断网续期演练](../../docs/diagnostics/2026-12-20-sliding-account-session.md)。
- 账号服务不代理大模型或媒体字节。Seedance 与百炼临时 Key 都由账号服务经本机回环
  请求模型凭据服务签发，火山 AK/SK、百炼永久 API Key 不下发。百炼临时 Key 继承
  主 Key 的模型权限，5 分钟内如泄漏仍可使用；业务配额仍须在百炼控制台限制。
  GLM、DeepSeek、MiniMax、OpenRouter、OpenAI 由账号服务按登录会话下发，所有有效登录账号
  沿用同一主模型授权范围。它们目前是供应商长期 Key，
  会进入客户端进程；退出登录无法撤销已被复制的 Key，密钥保护方式留待后续方案。
  服务端只下发凭据，绝不转发模型请求或流式响应。
- 桌面端和已发布的旧版移动客户端仍可能持有旧 IM 签名密钥。完成迁移后需轮换
  该密钥；仅从新包移除明文无法撤销旧包和历史源码中的密钥。

## 安装与部署

```sh
npm ci --omit=dev
npm test
```

服务端配置参见 `deploy/auth.env.example`，只把实际值写入服务器上的
`/etc/maichat/auth.env`（权限 `0600`）。`MAICHAT_SMS_ACCESS_KEY_ID` / Secret
需要具备短信发送权限；签名和验证码模板必须已经审核可用。数据库放
`/var/lib/maichat-auth/`，目录仅授权服务账号，定期备份 SQLite 数据库与 WAL。
部署时使用示例 systemd 服务及 Nginx 路由，并独立启动模型凭据与素材服务。

通用账号 API 的 Nginx 限流使用每 IP `60r/m` 稳态速率和 `burst=60 nodelay`：
客户端启动会并发领取资料、好友和多种凭据，突发余量不能按单个请求设置。
本地限流拒绝返回 HTTP 429、JSON `RATE_LIMITED`、`Retry-After: 1` 与
`Cache-Control: no-store`，避免默认的 503 HTML 错误页触发客户端 JSON 解析失败。
命名错误处理仅接管该 location 的本地拒绝；保持 `proxy_intercept_errors` 关闭，
业务服务自身的 429、鉴权、body 限额和其他 location 原样处理。示例见
`deploy/nginx-location.conf.example`。变更线上配置前须备份原文件并核摘要，执行
`nginx -t`，通过后平滑 reload；不因修改代理限流重启 Auth、轮换令牌或迁移数据库。

主模型凭据的 `api_keys` 保留 `glm`、`deepseek`、`minimax` 三个必需字符串，新增
可选字符串 `openrouter`、`openai`；领取旧凭据进程的响应时，缺少新字段会归一化为空字符串。
显式 `null`、其他类型、超过 4096 字符或含 ASCII 控制字符的 Key 均被拒绝；五字段
均为空同样返回 503，仅 OpenAI 非空也可领取。原始凭据 JSON 上限为 64 KiB，为五个最大长度字段预留 UTF-8
与 JSON 转义开销，公开响应仍带 `Cache-Control: no-store`。
OpenRouter、OpenAI 长期 Key 只配置在模型凭据服务，不能放入本账号服务的环境文件。
新增字段不改变路由、会话校验或既有供应商配置；上线顺序与受限配置回退见
`../model-credentials/README.md`。本地假凭据回归：

```sh
node --test account-model-keys.test.js service.test.js server.test.js
```

设备名额上线顺序：

1. 先备份账号数据库，以 `MAICHAT_AUTH_REQUIRE_DEVICE_SLOT=0` 部署新服务及
   数据库迁移，确认旧版手机仍能登录、刷新，扫码只能由带移动名额的新会话批准。
2. 发布并验证会提交正确 `device_slot` 的 iOS、Android 手机和平板版本；
   让客户端在收到 `SESSION_REPLACED` 或 `DEVICE_SLOT_REQUIRED` 后退出 IM 并
   展示重新登录提示。腾讯 IM 控制台需允许多平台登录，Android 同平台实例数
   至少为 2，才能同时保留 Android 手机和平板。
3. 确认准备停止旧版登录后，排空旧账号服务进程，将配置改为 `1` 并启动新服务。
   启动会撤销所有未分类会话，旧客户端必须升级才能再次登录；这一步会让仍在线
   的旧版用户退出。
   配置退回 `0` 也不会自动恢复已撤销的会话，用户需要重新登录。
4. 用五类设备分别验证登录、同名额替换、扫码批准和旧版请求拒绝；观察登录
   错误与短信发送情况，再决定是否继续保持强制开关。

旧配置 `MAICHAT_AUTH_ALLOWED_PHONES` 和 `MAICHAT_AUTH_OPEN_REGISTRATION`
不再影响发码。旧数据库中的 `sms_allowed_phones` 和 `auth_settings` 表无需
清理，也不再被读取；保留它们不会限制任何合法号码。

测试使用模拟短信，不会联系真实号码：`npm test`。iOS、Android 和桌面端的
源码已接入统一账号服务；正式服务部署、Android 真机短信与 IM 联调、桌面扫码
与移动端在生产环境的联调、微信和 QQ 官方 SDK 接入仍待完成。在旧 IM 身份
映射和密钥轮换完成之前，本服务仍只作为测试环境能力。新号码首次完成验证码
验证时会创建新 IM UserID。


## 多设备远程桌面媒体凭据

新版远控沿用 MaiIM 的登录和长连接。客户端以 Bearer 调用 `POST /v1/remote-desktop/ice`，正文只接受 `{"device_id":"本机安装标识"}`。设备 ID 与 MaiIM presence 一致。账号服务返回 `owner_user_id`、`device_id`、`user_id`、`expires_at`（Unix 秒）、`ice_transport_policy`（固定为 `relay`）和 `ice_servers`。未登录返回 401，未配置中继返回 503。响应禁止缓存。临时密码有效一小时，禁止写入日志和客户端持久化存储。

`user_id` 为 `rd_` 加 SHA256(`maichat-remote-v2` + NUL + 已认证 im_user_id + NUL + device_id) 的前 24 个十六进制小写字符。账号 `owned_account` 和设备 `0123456789abcdef0123456789abcdef` 对应 `rd_0f41444bc8e51e0eef0dba30`。远控仅签发临时中继凭据，发起端和共享端均须使用新版。

### 部署

1. 两台 Linux 主机均安装 [coturn 4.19.2](https://github.com/coturn/coturn/releases/tag/4.19.2)。将 turnserver 及其依赖放到 `/opt/maichat/rtc/4.19.2/`，非系统动态库放在其 lib 子目录。使用发行版签名包或匹配主机的构建。核对 `turnserver --version` 和动态库依赖。
2. 在目标机执行 `bash deploy/webrtc/install-node.sh PRIVATE_IPV4 PUBLIC_IPV4`。脚本只接受首次部署，独立生成根用户和受限服务账号可读的密钥。要求云网络支持同端口公网映射。入站开放 3478/UDP、3478/TCP 和 61000–61199/UDP，保持现有 MaiIM 入口。使用 TURN over UDP 或 TCP，只有 UDP 中继端口。关闭公网 STUN 和管理控制台，阻止私网及云元数据地址。未启用 TURN/TLS。
3. 只在账号机的受保护环境文件中配置 `MAICHAT_REMOTE_ICE_NODES`，值为一至两个 JSON 对象组成的数组。每项的 `host` 为中继公网 IPv4，`secret` 为对应节点的 `static-auth-secret` 原文，64 位十六进制小写字符串。各节点密钥与地址必须不同。使用 root 权限、0600 文件和 systemd 的 EnvironmentFile。禁止通过命令行参数传密钥。
4. 更新账号服务和 MaiIM，保留上一版启动配置供回退。用临时账号测试登录、定向邀请、过期凭据拒绝和两节点互传。变更密钥会影响现存连接。回退时先切回对应的旧应用和服务启动配置，再按需停用独立中继。无需回退数据库。

### 远控信令

升级客户端在 presence 中携带 `remote_desktop: 1`。在同一连接上发送 `desktop.signal`，body 为 `{peer,signal}`，peer 是目标账号的 im_user_id。下发为 `{type:"desktop.signal",from,signal}`。来源来自已认证账号，安装标识来自 presence。跨账号每次验证好友关系，单独重验对端登录。仅 discover 允许省略目标设备，其余动作必须明确一个在线目标设备。断开后不补发。具体媒体协商见 [Apple 原生远控](../../MaiChat/RemoteDesktop/README.md)。

### 好友会话已停用

好友关系只用于普通好友功能和原有的远程电脑查找。账号服务不签发好友会话授权。Session Sync 不再声明好友会话能力，不提供跨账号目录、历史、命令和回执，旧客户端的 `friend-session` 操作返回 404。同账号设备同步和独立的远控授权流程保留。

私人云盘每次操作均以已验证登录中的内部用户 ID 和公开账号 ID 配对校验归属，禁用账号或身份不一致时停止操作。媒体字节仍由客户端与私有 OSS 交互。工具调用不应向模型返回临时签名链接。

使用 `node --test account-friends.test.js session-sync-websocket.test.js cloud-drive-*.test.js` 在隔离环境核验账号、好友和同账号同步边界。

## MaiStudio 独立扫码与 iPhone 联调

先在仓库根目录运行 `node services/auth/studio-local.js 19111`。需要本服务已有的 Node 22 及依赖。
仅监听 `http://127.0.0.1:19111`，使用内存数据库、模拟短信和模拟 IM，不读取部署配置。退出后清空。
仅供本机进程使用，拒绝带浏览器 Origin 的请求。不要转发端口。以下请求均为 JSON，勿把凭据写入日志。

1. Electron 调用 `POST /v1/auth/studio/request`。传入 `app_id=maistudio`、独立安装的 `device_id`、`device_name`、`platform`（mac、windows 或 linux）、`code_challenge`。客户端用 32 字节随机数生成 verifier，对原始字节求 SHA-256 得到 challenge，两者都用无填充 Base64URL。返回 `request_id`、`qr_png_base64`、六位字符串 `display_code` 和 `expires_in=120`。二维码仅含 `maichat://auth/studio?request_id=<UUID>`。
2. 测试进程向 `POST /__test/phone` 发送空对象，取得同一模拟手机会话的 `access_token`，只在内存作为 Bearer 使用。模拟器测试用的 `POST /v1/test/studio-phone` 与其等价。两个入口只在 studio-local.js 内注册。
3. 手机以 Bearer 访问 `GET /v1/auth/studio/request/<UUID>`。仅首次扫码的手机会话可决定该请求。核对设备、应用和显示码后，向 `POST /v1/auth/studio/approve` 或 `deny` 提交 `request_id` 与字符串 `display_code`。已登录的手机、Mac 或 Windows 通过 `GET /v1/auth/studio/devices` 刷新当前主账号的有效设备，响应含 `app_id/owner_id/human/devices`，各项含 `device_id/device_name/platform/im_user_id/expires`。
4. Electron 以 `app_id/device_id/request_id/verifier` 调用 `POST /v1/auth/studio/claim` 或 `cancel`。202 的 status 为 pending、scanned 或 denied，denied 终止轮询。超时、取消及已消费返回 410。200 仅领取一次，返回 `app_id/device_id/owner_id` 和 `im`，包含 `sdkAppId/self/human/peers/sig/expires`，expires 为 Unix 毫秒。peers 是其他有效 Studio 设备 ID 到 IM 身份的映射。隔离服务额外返回 `im.mock=true`，设备列表顶层也带 `mock=true`，严禁连接腾讯。
5. 真实账号服务默认关闭此功能。独立测试环境需事先准备 HTTPS 测试域名、隔离数据库、专用腾讯 IM 应用和测试主账号。在该环境配置 `MAICHAT_STUDIO_ENABLED=1` 才会启用真实适配器，使用现有的服务端腾讯账号导入和签名配置。两端必须指向同一测试环境。真机当前的账号地址仍需为测试构建单独指定，手机上的 127.0.0.1 不指向开发电脑。不要在生产环境运行隔离脚本。

#### Studio 通过 MaiIM 收发

- 主账号的 `roster` 在 MaiIM 设备上返回布尔字段 `online`，供工作站图标使用。当前授权有有效长连接时为在线。仅用 HTTP 收件的安装在最近 30 秒内成功轮询过也视为在线。断开长连接后不沿用此前的轮询记录。旧服务或其他通道可能省略该字段，客户端保留原有授权状态显示。此字段不改变授权、离线投递、收件或历史访问权限。
- 新版工作站在 request 增加数值 `maiim_version: 1`，不支持旧通道时同时发 `maiim_required: true`。手机批准时也发 `maiim_version: 1`。双方协商成功后，claim 的 im 返回 transport=maiim、token、self、human、peers、expires 和 nickname。独立安装令牌只用于 Studio 消息接口，服务端只保存摘要。重新签发覆盖该安装上一次授权，不占用 MaiChat 登录槽。旧手机批准必需新版的工作站时，claim 返回 409 和 `studio_maiim_required`，不导入腾讯身份。未声明必需时仍允许旧版握手。
- 现有 HTTP 客户端通过 `POST /v1/auth/studio/maiim/<action>`，传 JSON 和 Bearer。主账号用原有登录，工作站用 claim 给出的短期 token。roster 返回当前设备、通道和同通道 peers，旧 devices 只列腾讯设备。send 接收原 `maistudio.session` v1 的 frame 和可选的 attachment、file_id。poll 最多 32 条，ack 使用该端已接收的投递 ID。未确认投递保留至授权到期，最长一小时。服务重启后从 SQLite 继续处理。过期、替换令牌或跨账号均不能领取原授权。
- upload 仅提交附件元数据，返回 file_id、upload_url 和 upload_headers。客户端直传，发送前服务端核对对象长度和类型。download 校验实时投递资格或同账号的历史来源后签发短期 read_url。单文件上限 20 MiB。生产入口使用私有云盘签名服务，独立前缀 `studio-mail/<account>/`，需要为该前缀配置私有访问和七天清理，详见[聊天原件的七天清理](#聊天原件的七天清理)。正式启用前需同步更新签名服务和反向代理的请求体、频率限制。
- 工作站命令审批仅使用当前 MaiIM 授权。工作站发出的 `progress` 用外层 `replyTo` 关联原始输入，内部 `turnId` 表示引擎执行轮次，两者可不同。状态 `approval` 的可选对象 `approval` 含独立 UUID `id`、原命令 `command`、可选 `reason` 和 `cwd`、毫秒截止时间 `expiresAt`。同 UUID 的重送不能延长有效期。工作站处理后用 `approvalClosed` 通知收起。
- 主账号用原生 SDK 的 `create` 传原授权 `target_grant` 和独立的 `frame` 对象，禁止使用普通输入、离线排队或附件。帧仅有 `ns`、`v`、新消息 `id`、`kind`（`approval_decision`）、`from`（owner/inbox）、`to`（原工作站和会话）、`replyTo`（原输入）、`approvalId`（卡片 UUID）、`text`（`deny` 或 `allow_once`）。服务验证授权及原输入，控制帧最多待投递 60 秒，投递成功仅代表已提交决定。工作站最终校验 10 分钟期限和未决回调。旧版保持电脑端审批。
- 主账号的 HTTP 工作站历史请求可同时传 `chat_version: 1` 和 `history_batch: 1`。服务按原授权和七天期限返回消息、附件描述与工具摘要。单次最多 10,000 行，含预览，客户端按解压后 12 MiB 设置响应上限。支持 gzip 的客户端可通过 HTTP 协商压缩。FC1 正文计入页大小。附件原件和命令详情仍用各自的授权读取接口。未协商批量的请求与共享连接保持每页最多 32 行。
- 工作站历史积压时，主账号可在 `history` 的 `chat_version: 1` 请求中加 `recent_desktop: true`。超过一页时预留最多 12 行、64 KiB 给近期公开回复、桌面发起的文件变更、跨设备聊天输入及其回复。命令步骤不占预览名额。若回复需要的输入还没读到，预览在预算内一并带回。仅正向扫描推进 `next`，必须按 `more` 续拉，并按原设备、授权、会话、轮次和条目标识去重。传输中断时可保持 `after` 不变，去掉批量参数重试小页。不得重发原任务或把历史页作为实时签收。
- 回归可运行 `node --test studio-history-batch.test.js studio.test.js`。设置 `STUDIO_BATCH_SAMPLE`、`STUDIO_CHAT_PREVIEW_SAMPLE`、`STUDIO_PREVIEW_SAMPLE` 和 `STUDIO_FC1_SAMPLE` 为四个不同的临时文件路径后，可用相同环境运行 `bash MaiChat/ios/MaiChat/scripts/test-studio-inbox.sh` 回放合成响应。
- 工作站发给本人、没有 `replyTo` 的独立图片，原件校验通过后同时投递并保存七天历史。历史页用 `chat_version: 1` 读取，`kind` 为 `attachment`，`turnId` 和 `itemId` 均为原消息编号，不创建用户输入。原任务的回复图片继续使用原输入编号作为 `turnId`。实时 ACK 不删除历史，接收端用 `file_id` 和 `history: true` 重新申请短期下载地址。同一授权下重投原图返回原收据，撤销或到期后不能重新签发。
- 本地入口仍为 `node services/auth/studio-local.js 19111`。仅绑定回环，使用内存账号和模拟对象存储。测试令牌只保存在内存。SDK 和宿主接入说明见 [MaiIM SDK](../../MaiChat/MaiIM/README.md)。

#### 工作站原生长连接

SDK 用 `wss://ichat.life/api/v1/session-sync/ws` 表示可信来源。直连先试 QUIC，依次可回退到 TCP/TLS 和 WSS，HTTP CONNECT 代理只走 WSS。网关把代理前缀去掉，传给 `/v1/session-sync/ws`。握手需要安装短令牌，连接按账号、安装和授权代次绑定。每次收发都重新核对授权，禁止以工作站身份登记主账号 presence、执行主账号操作或使用刷新凭据读取邮件。过期或换代后重建连接。

- 每个请求包含 op、id 和对象 body。id 由 1–64 个英数字、下划线或连字符组成。允许的操作为 `studio.roster`、`studio.poll`、`studio.send`、`studio.ack`、`studio.defer`、`studio.upload`、`studio.download` 和 `studio.detail-reply`。与 HTTP 接口复用同一个授权处理器、投递记录及回执。响应 type 为 response，按 id 返回 status 和 body。409 仍表示冲突，401 表示需要重新核实授权。握手失败或中途断网本身不能证明令牌失效。
- `studio.changed` 不带消息正文，用来唤醒首拉、在线收件、延后重试、目录请求和工具详情请求。名录变更带 `roster:true`。账号进程在扫码签发、续期、退出或撤销后调用仅同机可达的 `POST /internal/maiim/studio-roster`，只传作用域摘要。消息进程独立复核原授权，事件本身不授权、不提供名录。不要将内部接口配置到公网。连接提示不触发系统横幅，APNs 仍只提醒最终回复。
- 已连接的工作站在授权撤销、短令牌换代或到期后立即停止业务处理。如果由服务端先发现失效，发送一次无正文的 `studio.changed` 唤醒客户端。原通道最多保留 5 秒，仅用于按请求 id 返回 401。新连接可直接替换旧通道。客户端只对仍在使用的那一代凭据处理 401，合法续期换代时忽略旧通道的迟到响应。握手失败、意外断开或账号服务暂不可用都不能证明登录被撤销。
- 隔离测试以 `localStudio()` 取得内存服务器，启动后可调用 `startStudioTransport({mode:'quic',executable})`。返回临时会话地址、CA、局部代理和仅含传输方式与操作名的 events。退出时先 await 关闭会话服务器再关账号回环。Windows 在 VS x64 开发者环境运行 `scripts/build-studio-loopback.ps1 -OutputDirectory <临时目录>`，测试网关仅绑定 127.0.0.1，不得部署。生产保持 Unix 私有通信。

工作站可在 `POST /v1/auth/studio/request` 设置 `keep_login: true` 和 `maiim_version: 1`。申请和扫码信息回显选择。只有最终协商成 MaiIM 时，首次 claim 才额外返回顶层 keep_login 和 refresh_token。续期凭据由工作站保存在系统安全存储，服务只存摘要。没有凭据时沿用短期登录。

- `POST /v1/auth/studio/renew` 和 `logout` 使用续期凭据作 Bearer，JSON 传 app_id=maistudio、owner_id、device_id、grant_id。renew 可在断网自然到期后恢复，返回原三项身份、keep_login 和完整 im，保留原 grant_id 和续期凭据，替换一小时访问令牌。并发时以最后一次签发为准，客户端需串行操作。logout 立即撤销两种令牌并返回 ok。
- 手机用自己的登录调用 `GET /v1/auth/studio/logins` 可查包括断网设备的保持登录列表。用同样四字段调用 `POST /v1/auth/studio/revoke` 只撤销匹配的一代。管理列表不能用于发送。400 表示参数错误，401 表示登录无效，403 表示身份不符，409 表示授权已更换。网络故障或 5xx 可退避重试。

Studio 的设备关系由 MaiChat 主账号授权目录管理。登录不调用腾讯好友接口，不要求主账号或其他工作站具有好友名额，也不会清理旧关系。
接收端仍须核对当前主账号、设备身份、授权期限和实际发送方。单聊传输还受腾讯 IM 应用的好友关系检查配置影响，登录成功本身不能证明非好友单聊已开通。

Studio 不领取 MaiChat access/refresh 会话，不挤占 mac/windows 名额。设备按主账号、应用和安装 ID 复用托管 IM 身份，授权一小时。首次导入较慢时 claim 返回 scanned，下次轮询再领取。未选择保持登录或使用旧通道时，到期需重新扫码。多实例并行注册与外部 IM 操作失败后的补偿尚未做预发验证。

手机从「扫一扫」确认后，每台已授权电脑在桌面和手机的好友列表各显示为一位「昵称 · 电脑名」好友。昵称来自扫码授权的主账号，可在 MaiChat「我的 → 个人资料 → 昵称」修改，未设置时显示公开账号 ID。电脑名由 MaiStudio 在申请扫码时提供。点选好友直接打开该电脑的会话目录。同名电脑按安装 ID 排序编号，名称不参与路由。使用腾讯 C2C 自定义数据的 `maistudio.session` v1 协议，`owner/inbox` 向设备的 `catalog` 查询目录，向实际会话发送 input。按真实发件人、设备、会话、replyTo 校验响应。历史、草稿与未读在当前终端按账号、电脑和会话保存，不保证离线补拉。实时进度只显示状态，审批和提问仍需在电脑处理。

回归可在本目录运行 `node --test studio.test.js service.test.js server.test.js`。手机侧在 `MaiChat/ios/MaiChat` 目录按 `scripts/test-studio-inbox.swift` 文件头命令编译运行。模拟器 UI 用例 `DesktopLoginUITests/testStudioLoopbackScanner` 需要给测试进程指定 `MAICHAT_STUDIO_TEST_PORT` 为上述端口，仅 Debug 模拟器支持注入扫码结果和隔离回执。

### MaiIM 共享投递模块 1.1

独立部署采用两个进程，各自管理一份数据库。普通腾讯 IM 的消息仍由腾讯适配器直接收发。

| 进程 | 端口示例 | 负责范围 |
| --- | --- | --- |
| `server.js` | 9100 | 主账号登录、安装扫码、授权签发和名录校验。只读内部接口 `GET /internal/maiim/authority` 按当前登录返回路由信息 |
| `session-sync-server.js` | 9102 | 原生和连接器 Session、Studio 消息、附件引用、设备投递和确认。共用 Session 消息库中的 `maiim_pending` |

单机两进程分别开启 `MAICHAT_STUDIO_ENABLED=1`。反向代理沿用原有客户端路径，只将 `/api/v1/auth/studio/maiim/` 转给消息进程。扫码和旧设备目录仍由账号进程提供。内部授权路径只允许同机环回访问，不可配置到公网。每次消息操作重新授权，无法核验时返回 503，不降级。附件启用时消息进程也需从受控配置获取原有私有 OSS 签发服务的地址和访问配置。不得把密钥放进仓库或测试产物。集群账本与对等预览未接入此变更。

Session 的每安装版本确认保留七天上限，Studio 任务信箱仍受授权与一小时上限约束。单端 ACK 不推进其他端收件进度。新客户端以 `delivery_version:2` 识别 Studio 增量能力。`studio-local.js` 在隔离测试中共用一个临时端口，仍使用两份内存库。运行 `node --test maiim-process.test.js` 可核对实际的两个进程、数据库隔离和断开账号服务后的行为。

- `poll` 的 `after` 只用于扫描，响应 `next_cursor` 在有下一页时返回。临时失败项可用 `defer` 提交 `ids` 和 `delay_ms`，每次最多 32 项、延迟 1–60 秒。旧 ACK 不影响新版本。旧端可以继续按原协议请求。
- `sync_inputs:true` 为已登录的其他主账号安装返回仅显示的输入副本，不能当作工作站命令。工作站的实际收件资格绑定 `grant_id`。重新扫码使旧队列失去执行资格，旧操作 ID 在有效期内仍可核对原收据。未确认来源或授权不匹配不得退回其他通道。
- `upload` 允许传原始 frame 和 target_grant，已提交的同一帧和附件元数据返回 accepted_id，无须再次 PUT。对已提交的操作 ID 不得更改原件。服务在提交前按原协议核验对象元数据。
- 旧数据切换前先备份、冻结旧写入并排空在途操作。离线工具 `migrate-studio-receipts.js` 的 `importReceipts(source,target)` 从只读账号库向已初始化的消息库导入尚有效的原操作收据，保留原库不变。未核验旧授权的记录隔离为只读去重凭据，不执行旧输入。它不迁移旧附件字节、历史页面或在途任务。服务启动不会自动迁移。确认完成前不要切换生产代理或并行运行旧写入者。

### 普通消息本地试验

小范围联调时，账号进程和消息进程应配置同一份 `MAIIM_TRIAL_ACCOUNTS`，例如 `alice,bob`。填写登录账号的 account_id，不能用 IM ID、设备名或登录会话 ID 替代。显式名单最多 64 项，空项、空字符串和通配符会使启动失败。名单限制普通自研消息与好友转交入口，好友关系查询还要核对对方也在名单内。原有聊天、设备发现和工作站授权保持各自的校验。启用名单时禁止预设群成员。未设置该变量时没有名单限制，因此停止试验时先关闭两个功能开关，保留名单直至两边都确认停用。

消息进程默认关闭自研普通消息。仅在隔离配置中设置 `MAIIM_CHAT_ENABLED=1`，需要测试群时由服务维护 `MAIIM_CHAT_GROUPS`，示例为 `{"trial":["user_a","user_b"]}`，各值为测试账号的 IM ID。预设群只供隔离联调。create-group 另可创建自研群，逐人核对已接受好友，groups 按当前登录返回群名录。尚未与正式群成员变更、禁言和退群事件同步，不能直接用于生产。单聊按账号服务的好友关系判定。工作站凭据不能当作普通登录使用。

Qt 和 iOS 本地运行时显式设置 `MAICHAT_IM_TRANSPORT=maiim` 选择普通消息试验线路，默认保持腾讯。线路选择只作用于本次启动。授权账号向消息进程 `/v1/session-sync/im/{send,poll,ack,defer}` 发 POST 请求。发送体使用 operation、receiver、group_id、kind、content，身份由服务核定。重复操作和内容一致时返回原收据，内容不一致返回 409。试验消息及去重记录最长保留七天，收件按登录分别确认。仅对持久化完成的项确认，不以扫描位置代替确认。原有 Session 和工作站路由独立于普通消息试验选项。

自建群和预设群的当前成员都可以调用 group-members 查看成员。只有自建群的群主可以用 remove-member 移除其他成员，非群主可以用 leave-group 退出自建群。群附件在申请上传、提交和重新获取下载地址时检查群身份。已签发的下载地址按原到期时间失效。群引用必须指向本群中发送者可见的同一条记录。群聊禁止自定义控制消息。各端支持群媒体前，仅作隔离验证。

block、unblock 和 blocked 管理自研线路的屏蔽名单。屏蔽后拒绝对方的新单聊和附件提交，群成员关系不变。user-status 每次最多查询 100 个 IM ID，只返回未相互屏蔽的好友。在线表示当前消息进程在 45 秒内收到该用户的轮询。重启后由下一次轮询恢复，不代表工作站在线。

find-messages 只读本账号可见消息，最多 100 个 ID，响应过大需分批。clear-history 仅清理当前账号在指定房间的普通会话副本，保留对方副本及原发送操作的去重记录。同一次清理重试使用同一个 operation，避免再次删除新消息。新接口都沿用普通 IM 的灰度限制。

查询操作有 history、conversations、unread、mark-read 和 receipts。group-readers 仅限仍在群内的原发送者，按消息 ID 返回仍在群内的原收件人的已读与未读列表。before 只接受本账号对应会话页内的消息 ID，through 为已读位置。upload 和 download 复用已有对象签发，客户端直传。消息服务只接收元数据及对象 ID。签发能力、前缀权限和存储生命周期需独立验证，消息历史有效期不保证对象仍可下载。

执行 `node --test services/auth/maiim-chat*.test.js` 可以在内存库复测。将 MaiChat/MaiIM/tests/ChatRoundTrip.cpp 链接本机的 MaiIM 静态库，然后执行 `node services/auth/maiim-chat-roundtrip.js <本地测试程序路径>` 可对照两个账号的 SDK 请求与 SQLite 状态。生产开放前仍需接入正式群权限和账号数据清理流程、验证容量限制及联调各端，不能以本地测试替代。

### 好友定向转交的本地验收

默认关闭。测试账号服务需要提供 `POST /v1/friends/relationship`。该接口校验双方当前关系，返回好友账号 ID 和关系代次，删除后重新添加好友会更换代次。它不授予执行权限。旧的 `friends/session-access` 和 `session-sync/friend-session` 保持关闭。

在独立消息进程配置 `MAIIM_SESSION_RELAY_ENABLED=1`，自研普通单聊同时使用 `MAIIM_CHAT_ENABLED=1`。Qt 和 iOS 测试启动时使用 `MAICHAT_SESSION_RELAY=1`，双方的 `MAICHAT_IM_TRANSPORT` 选同一条线路。运行中不切线。未配置这些开关的客户端和服务保持原行为。

以下操作均使用登录账号向 `/v1/session-sync/im/relay/` 发送 POST，请求带启动时确定的 transport。登录、好友、目标和授权变化时重新校验。

| 操作 | 用途 |
| --- | --- |
| grant / list / revoke | B 向好友 A 授权 15 分钟，限定单个转交安装、目标登录和会话代次。A 只看到别名、共享引用及到期时间。B 可撤销 |
| prepare | A 提交稳定操作 ID、文字、共享引用和可选本机来源会话。只返回由 A 经单聊发给 B 的 input 包。重复请求不创建新任务 |
| receive | 用单聊回调给出的真实发送者核对原始包。B 侧事务认领并复用 session.submit 或 session.invoke。A 侧的回程包只做展示 |
| pending / confirm | B 查询待回传的 receipt、result 或 error，按相同单聊线路发送，成功后确认对应 ID。确认丢失按原 ID 去重 |

输入只允许文字，结果只取与宿主确认的执行轮次相同、已完成的助手文字。无可靠轮次就不猜测结果。撤权时取消尚未被取走的输入，已经开始的工作不能由撤权推断成未执行。正式环境切换之前还需独立确认访问范围和账号数据维护。

从仓库根目录执行 `node --test services/auth/maiim-relay.test.js services/auth/maiim-relay-process.test.js services/auth/account-friends.test.js`。进程测试使用回环 HTTP、隔离账号服务和 SQLite，不需要真实用户凭据。

### MaiIM 普通聊天的连接、群和会话设置

保留上述账号认证和灰度名单。此次更新没有修改默认线路，也不会自动给旧客户端开放群媒体。客户端和服务需要配套验收。

- connect 校验当前账号并返回 user_id。poll 维持当前安装的在线状态，disconnect 仅移除此登录。watch 接收 users、上次的 after 和最多 10000 毫秒的 wait_ms。响应带 cursor、status 和 profiles，刷新时重新核对好友和屏蔽关系。在线状态与等待通知限于当前消息进程。
- set-avatar 只接受已登录账号使用头像上传流程取得的稳定 avatar_url。profiles 返回本人及可见好友的头像地址。客户端继续使用现有 OSS 上传流程，不提交本地路径、临时签名或图片正文。
- invite-members、dismiss-group 和 mute-member 使用 group_id。仅自建群群主能修改。邀请使用 members，要求均为已确认好友，群总人数上限 20。禁言使用 member 与 seconds，0 解除，最长 30 天。预设测试群不可修改。检查群成员身份后方可拉取历史和申请下载。已签发的链接按原时限失效。
- recall 使用消息 id，仅发送者在两分钟内可撤回普通消息。服务更换投递票据，在原消息位置保留同 ID 的撤回标记，去除正文和附件引用。客户端保存替换结果后才确认。撤回不会删除其他人已经独立保存的文件。
- set-preferences 在 receiver 和 group_id 中任选一项，并传 pinned 或 muted。preferences 返回 rooms。置顶影响会话排序，免打扰保留未读。具备推送签名的 iOS 构建在既有 session_push 注册中显式设置 chat 后才接收普通聊天摘要。通知不携带正文或联系人标识。APNs 需要原有凭据和匹配的签名环境，默认不开启。

#### 工作站七天历史

登录后主账号调用 `POST /v1/auth/studio/maiim/history`，首屏发送 `{"after":0,"chat_version":1}`，后续带上次 next，more 为真时立即继续。每次重新登录从 0 开始，按账号、原工作站、原授权、会话、轮次和消息项合并显示。created 是该条消息被服务端接收的时间（毫秒），分片正文使用最后一片补齐的时间。同一轮共享 position 和七天截止时间 expires。每页返回 ownerId、human、sources、rows、next、more 和服务时间 now。客户端按 position、seq 排序，撤下过期数据和 sources 中已缺失或不匹配的来源。老客户端不传 chat_version 仍只获取电脑主动发起的 AI 公开正文。

- MaiStudio 本地发起的轮次沿用 desktop- 加小写 UUID v4。归档工作站通过 owner/inbox 送达的 AI 公开文字和 FC1 文件变更，不接收该轮的本地输入、其他工具或附件。
- MaiChat 发起的轮次以服务端接收并绑定到实际工作站授权的 input 为起点。离线排队输入在目录核实后释放时归档。只收同账号、安装、原 grant、会话及 replyTo 匹配的后续内容。kind 包括 input、message、result、error、tool 和 attachment。正文分片收齐后显示，长终态标记不重复显示。重试、续期和再次阅读都不会重置七天期限。旧版未归档的输入和已过期数据不补录。
- 只有 owner/inbox 的 input 携带有效附件时允许 text 为显式空字符串。语音、图片、文件不再插入默认指令。无附件、工作站互发、缺字段、非字符串和纯空白仍拒绝。需同时更新发送端、服务、接收端和内嵌 MaiIM SDK。
- 只读附件由原账号携 `{"file_id":"…","history":true}` 调用 download。签发前后均核对授权来源，校验返回元数据和下载字节。实际可播放依赖原件仍在私有存储内。切勿将临时 URL 保存到历史库。
- 工作站返回的已完成命令摘要可归档。仅对新收到的命令向原工作站请求有界详情，不可用时只保留摘要。仅在同一代实时授权有效时返回已核实的命令和输出。明确自然过期后只保留普通历史读取权。授权替换、撤销、账号失效及无法核实来源时拒绝。历史页不提供发送、执行、审批、回执或扩展授权的能力。

#### 工作站与创作中心通知

iOS 需启用 APNs 并通过 session_push 注册，工作站需显式设置 studio。MaiStudio 本地轮次和 MaiChat 发起的工作站轮次只有 result 进入提醒。电脑主动回传的长答复需同时收到终态标记和全部正文分片。通知仅携带通用提示和不透明会话路由。读历史不会再次推送。工作站本地轮次的通知记录不进入设备收件箱。

创作中心将可展示的 assistant 正文与同一 turnId 的 completed 终态关联，允许终态单独到达。缺少明确终态的旧端不会触发提醒。推送去重表 maiim_final 随信箱清理、删号和故障切换同步，升级集群时账本和副本使用同一版表结构。中间进度、审批、提问、工具、独立附件、取消和失败不触发上述通知。客户端未读计数独立更新。普通好友通知策略保持原样。

工作站保持 maistudio.session v1。progress 中只有 state 为 commentary 的公开段落会作为正文显示，按原始请求与 itemId 去重。分片序号 part 从 1 起，parts 不超过 256，seq 用于段落排序。长终态正文和普通进度使用相同的可靠收件路径。客户端必须在分片落盘后再确认，不能以已收到终态为由丢弃迟到正文。
