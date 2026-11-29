---
name: builtin-media
description: Plan local audio/video transforms and inspect FFmpeg help before complex filters or encoding.
---

# Local media workflows

Use the real `ffmpeg` and `ffprobe` tools available in this App. Use `tool_help`
with `{"arguments":["media","-h"]}` for this platform's registered tools;
load exact schemas through `tool_search` before invoking a deferred tool.

For a local edit, probe the input with `ffprobe` first: `{"path":"input.mp4"}`.
Use the actual duration, stream indexes, frame rate and color information. A
filename extension or requested size does not establish the source format.

FFmpeg takes an argument array without the program name. Read focused help
before building a complicated command:

```json
{"arguments":["-h"]}
{"arguments":["-h","filter=scale"]}
{"arguments":["-h","encoder=libx264"]}
{"arguments":["-filters"]}
```

Help returns `status`, `text` and `text_truncated` automatically. Read both the
status and text: an unknown topic may have explanatory text with status zero.
A codec example does not guarantee that codec exists in this build. If help is
truncated, narrow to the relevant filter/encoder instead of assuming it is a
complete manual. For diagnostics from an actual transform, `capture_log:true`
returns the existing bounded diagnostic log, rather than enabling help capture.

A simple resize with an explicitly new destination is:

```json
{"arguments":["-i","input.mp4","-vf","scale=1280:-2","output-resized.mp4"]}
```

Choose a fresh output path and keep the source. Stdin and overwriting are
unavailable. Resolve permissions through the current workspace and normal tool
approval; a Skill does not grant access. When combining clips, compare their
streams and time bases before selecting concat/copy versus re-encoding. Use
focused filter help for crop, subtitles, timing, audio mixing or analysis; do
not invent an all-purpose image/video CLI for unrelated tools.

After a successful conversion, probe the new output, verify it is nonempty and
check its duration/streams against the request. A destination left after failure
is not a completed artifact. Deliver through the registered agent file/media
presentation tool only when the user requested it. Provider-backed media tools
require their own capability discovery and any paid-operation approval.

## Time ranges and multiple inputs

For a frame-accurate segment, verify that the requested range fits the probed
input, then put `-ss` after `-i` and supply duration with `-t`, for example:

```json
{"arguments":["-i","input.mp4","-ss","12.5","-t","8","segment-new.mp4"]}
```

This example allows re-encoding; do not silently add `-c copy` when exact cut
boundaries matter. Stream-copy cuts depend on keyframes. For a no-audio source,
do not reference a nonexistent audio stream in a filter graph.

Before concatenating clips, check resolution, pixel aspect ratio, frame rate,
color/HDR mode and audio layout/sample rate. If they differ, normalize each
input explicitly and use the concat filter, after reading
`{"arguments":["-h","filter=concat"]}`. Reset segment timestamps as that help
requires. Never guess an extra output label: filter outputs must match the
filter's declared output count, and input labels use zero-based input indexes.
For a failed graph, use the returned graph/diagnostic context to correct the
actual command instead of repeatedly changing unrelated pixel formats.

For analysis such as volume or black-frame intervals, read that filter's help,
choose a bounded range and set capture_log=true. The tool's diagnostic tail may
be truncated; do not interpret missing earlier lines as proof of no events.

## Ark assets and paid Seedance

When ark_assets/seedance_video are listed, read their schemas and discover for
actual configuration, variant support and verification status. Schema acceptance
alone is not proof of availability. Seedance2.5 is disabled; Mini is the default
2.0 variant, with Fast/standard selectable through the actual model field. Confirm model,
duration, ratio, resolution and audio before any paid submission, through the
normal per-paid-call approval path. A temporarily disabled capability is not
enabled by retrying or reading this Skill.

ark_assets lists/creates/reuses groups, registers an Ark-accessible HTTPS image
URL, or uploads local JPEG/PNG and MP4/MOV through the short-lived OSS signer.
Local video is bounded to200MB. The configured asset project must match the
video key. Keep credentials, one-time tokens and signed URLs private.

For a real portrait, begin_real_validation gives a one-time H5 link for that
person. After manual verification, get_real_validation returns the verified
LivenessFace group; its token expires after30 minutes. A verified group belongs
to one person; multi-face media may be rejected. AIGC is for fictional subjects,
not authorization for a real person. Never infer group type from a filename or
alter a face to evade provider review. Reuse appropriate groups for related media.

Registration is asynchronous. get_asset must reach Active with the correct
Image/Video type before asset:// IDs are used; processing failure or timeout is
not admission. Prepare local paths with an existing asset_group_id/type. Each
prepare registers at most one file; repeat with returned prepared_arguments
while processing, without reuploading the same source. delegate accepts IDs,
not local paths. Strict first/optional-last frames cannot mix with reference
images; the reference bound is nine. edit/reference/extend use exactly one
supported video asset or completed Seedance task in this AI conversation, never
an external video_url. Discover supplies the variant duration/resolution matrix.

The App normally tracks tasks automatically; continue is diagnostic. Cancel
only queued tasks; delete only already delivered terminal records. Running
work does not become cancellable by changing the action. Verify final media
before presenting it with the actual agent_send_media tool.

## Existing local GGUF models

llama is a bounded CPU library subset, with no downloads, network, stdin, video
or output-file mode. Use an accessible existing GGUF via -m/--model and prompt
via -p/--prompt. Supported controls are -n/--n-predict, -c/--ctx-size,
-t/--threads, --temp, --seed and --no-conversation. One local image needs --image
and a matching --mmproj projector. Do not invent other upstream CLI flags.
["--status"] inspects residency; ["--unload"] releases an idle runtime. Unload
rejects observed busy work and never cancels another request; a concurrent
request after the check can still make it wait.
