# Desktop 5.0.2 Windows delivery evidence

## Frozen source and scope

Product commit: `36ea750b9576361a84ae41cf6906a8e4a86a5b08`; Desktop tree `cec18d842f9ab076387bf0993e0793420a99c8b7`. Tag `v5.0.2` points to that commit. The coordinator created exactly one draft, GitHub release ID `464887760`, and remains the sole publisher. At this checkpoint it is still a draft pending macOS same-source artifacts and acceptance.

The owned Windows consumer was backed up, fast-forwarded to this exact commit, and checked clean apart from approved nested Qt overlays. Normal Release build passed in 57.074s: real client, local preview OFF, FFmpeg/OpenCV/Portrait/Remote Desktop ON. Build deployment verified 116 PE imports. Android/iOS and the unfinished shared Skill work are excluded; six committed built-in skills were verified in the actual executable, including the unchanged 5993-byte builtin-files guide.

## Runtime checks

- Native MainWindow suite: 197 passed, 0 failed, 2 skipped, 96.55s. Skips: live avatar URL not provided; dedicated native-handoff recording not requested.
- Ordinary IM second-round five-contact synthetic sample: click 4.895–6.413ms, viewport paint/capture 11.325–13.760ms, 30-row completion 62.282–67.196ms. No old-build comparison. Ordinary IM still rebuilds rows; Creation caching measurements cannot be applied here.
- 30 typed keys: plain key/paint 10.474/18.972ms total, 3840×2160 inline image 12.722/16.696ms total, document resource reuse true. A later dedicated capture also passed. These are owned fixtures, not all-device timing guarantees.
- Native Agent suite initially 217 passed / 1 failed. Qt reported `OleSetClipboard: Failed` and `Unable to obtain clipboard` before the video-paste assertion. The initial failed run is retained. A content-free OpenClipboard/CloseClipboard availability check succeeded; the same unchanged test binary (`06a33ce8edee101fa3969df77fa39c58c93b1143935d51e5ae69ebc18218e772`) independently passed the failed case, 3/0 including setup/cleanup. The full initial run is not relabeled all-green.
- Fifteen additional native CTest suites passed: task dialog, video dialog, raster document, MSVC include dependencies, Qt runtime, Markdown view/renderer, local host tools, diagnostic UI/controller/protocol, message/input dialogs, file preview and UI zoom. Total 340.44s. The complete video suite took 309.67s; a read-only debugger inspection of this owned test observed the final HDR test and detached. Diagnostic pauses are included in elapsed time; this is not a performance benchmark.
- Actual screenshots were inspected for ordinary IM/draft, contacts list gutter, neutral tooltip edge, inline image plus typed text, and the retained header remote-desktop icon. No real peer request was issued. The first private visual runner invocation passed only its first selector because PowerShell array binding dropped the others; explicit array binding then executed all three remaining slots (5/0 with setup/cleanup). The complete MainWindow CTest run was unaffected.

## Packages and upload

Production repository packagers generated the full portable ZIP and NSIS Setup. Setup was statically extracted, never installed over a user's App. Staging, actual ZIP and actual Setup payloads each contain the expected 87 application files. Their 37 application PE files have no missing dependencies; the extracted installer also has five installer-support PE files. Expected README differences between portable and installer are recorded.

All three isolated bare-PATH smoke runs returned 0, reported version 5.0.2 and the same executable SHA `c3208fa337757f39cf8a316c444b1a8391f69d9f0bebf7bd9c616b2df534e304`. Three copies passed owned OCR against their own packaged ONNX Runtime. Seven embedded face/segmentation/OCR resources and five sidecar model pins were checked. Windows App and Setup remain unsigned.

| Asset | Bytes | SHA-256 |
| --- | ---: | --- |
| MaiChat-win64-v5.0.2-20261201-36ea750b.zip | 262010320 | `52cc38a2e37eebf30a95f54883e58234f5c0b1d5055a79280c11393db5cab422` |
| MaiChat-Setup-win64-v5.0.2-36ea750b.exe | 220619543 | `9de100f0b91c3d3cf8eceb716ed56838cb9a6e7c1b2cd1930bf60a61c3ad0acf` |
| release-manifest-win64.json | 147011 | `f80395a6c2eb708669efea6389e6035a10680c05ddd033f903da5fdf2cd990b9` |
| SHA256SUMS-win64.txt | 312 | `21eb5b3dd9a382f9cdba42db05a9d8cab39bb0eec0f96cee7fa8b99e687e6c9e` |

All four uploads returned native exit 0. GitHub asset readback matched each size and digest; the two metadata files were downloaded and compared byte for byte. Private receipts and raw failures are preserved in `.cache/release-5.0.2-20261201/`. The previous public 5.0.1 release and assets are not modified. Publication requires the same-source macOS proof and four Mac assets, then the joint eight-asset/tag check.
