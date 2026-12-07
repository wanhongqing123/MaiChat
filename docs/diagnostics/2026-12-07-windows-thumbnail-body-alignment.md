# Windows thumbnail/body alignment acceptance

## Scope and reproducible expectation

On 2026-12-07, independently consume Mac's shared Qt product commit
`0f2703e10ead48e7b83563572268ee353072944d` on Windows. In an owned ordinary IM
conversation, show a Chinese text reference followed by opaque portrait (180×400),
landscape (600×200), and small (60×90) images at UiZoom 1 and 2. Actual image pixels
must align with the body content edge. Click each image, verify opening animation
uses the visible pixmap rectangle, Escape back to that rectangle, and retain the
message row geometry. Existing native preview/window/background behavior must pass.

This is Windows evidence; Android 299 and the Mac/iOS results do not substitute
for it. No new product/test source was written during this acceptance. The normal
Release OFF/OFF build lane `.cache/r311/src` / `.cache/r311/build-msvc` was reused.
QtTest reports Windows 11, Qt 6.12.0, MSVC 2022. GUI tests used `QT_QPA_PLATFORM=windows`
and fresh owned profiles. No user conversation/account was loaded or sent a message.

## Old implementation and source binding

The original Windows lane was at `1d4e1addbf7a489880f0d5553fdb29e818330840`.
Only the new committed `MainWindowLayoutTest.cpp` was overlaid for RED; product
`MainWindow.cpp` remained unchanged. Native RED returned 4 passed / 4 failed /
0 skipped: both landscape cases passed, both portrait and small-image cases failed.
The first nonzero result and six captures remain intact.

The overlay was then restored to its original committed bytes and the lane fast
forwarded to exact `0f2703e1`. The only desktop/Core changes since its old head are
the shared MainWindow image alignment/sourceGeometry change and its test. Root's
paused Skill draft, known Qt source overlays and icon overlay were preserved and
checked by the existing source guard. No Loader, Graphics, Panel or Markdown
product edit was made by this Windows acceptance.

## Native result and inspected images

| UiZoom | Source | Old image minus text (logical px) | New image minus text (logical px) |
| --- | --- | ---: | ---: |
| 1 | Portrait | 72.00 | -1.33 |
| 1 | Landscape | -1.33 | -1.33 |
| 1 | Small | 108.67 | -1.33 |
| 2 | Portrait | 188.00 | -2.00 |
| 2 | Landscape | -2.00 | -2.00 |
| 2 | Small | 248.00 | -2.00 |

The small negative residual is text glyph bearing. New image leading positions
are 414 / 598 logical px; text ink begins at 415.33 / 600.00. One original portrait
and all six final actual window captures were inspected.

New six rows plus `imageBubbleUsesNativePixmapPreview`,
`imagePreviewKeepsTheSameVisibleWindowDuringAnimation`,
`maximizedImageBubbleOpensOnlyOnePreview` and
`imagePreviewKeepsConversationBackgroundStable` (normal/maximized) passed:
**13 passed / 0 failed / 0 skipped**, including init/cleanup, 12.164 seconds.
All six sources were fully visible after ordinary decoding/layout; opening start
rect and closing end rect matched the actual pixmap rect. No cropped-source
fallback or relaxed animation assertion was needed in this final Windows run.

At UiZoom 1 the 1280×850 view capture is 1920×1275 pixels (capture ratio 1.5).
UiZoom 1/2 is not an independent display-DPR matrix. RTL/outgoing-specific pixel
cases and Loader high-DPI decode changes are outside this acceptance.

## Normal build, payloads and startup

Normal `maichat` Release build passed with `MAICHAT_USE_FAKE_CLIENT=OFF` and
`MAICHAT_LOCAL_PREVIEW=OFF`; post-build windeployqt/runtime dependency validation
completed before any app smoke. The existing QThreadPool discarded-future compiler
warning remains a warning, not a build failure.

- EXE: 191,289,856 bytes, SHA-256
  `8ce54c3cd3d156f556db9d3563f6ad2a8f34769f415fc477faf225abc64e2385`.
- Private ZIP: 262,126,507 bytes, SHA-256
  `654e555b86cada7201917225815ba40fead65a9de66d884503daa668716f0bec`.
- Staging and actual ZIP extraction: 87 exact-hash files and 37 application PEs
  each, no missing non-system imports.
- Bare-PATH independent-profile smoke from staging: PID 12052, exit 0; from actual
  ZIP extraction: PID 75860, exit 0. Both used the exact EXE SHA above.

Evidence root `.cache/qt-image-alignment-windows-20261207/` contains RED/GREEN
freeze manifests, build/test logs, original result files, six captures per phase,
PE manifests, smoke receipts and `final-proof.json`. The verified private ZIP is
retained under `green/dist/` for review. After proof, only the two owned temporary
staging/extraction directories (870,132,102 bytes) were removed; `cleanup.json`
records checks. Active build output, raw RED failure and small evidence remain.
The user's running desktop App, other-task artifacts and published 5.0.5 assets
were not replaced. iOS 246 installation/startup remains the Mac side's independent
verification boundary.
