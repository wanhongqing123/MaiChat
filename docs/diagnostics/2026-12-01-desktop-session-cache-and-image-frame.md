# Local session page retention and white image-preview frame

## Reproduction and scope

2026-12-01, Windows11 x64, native Qt6.12.0 Release/MSVC2022. Base commit `1864367dd27c28e351ff494d476eb4728087e834`; Root remains the sole Desktop product writer. This follow-up does not change the published5.0.1 assets/tag or install/stop a user application.

The user reported slow right-hand messages when selecting among five **local Windows** sessions, asked to reuse views instead of destroying them, and explicitly preferred10–20 recent conversation UI pages. Database history and composer drafts are separate from these retained controls. A second screenshot requested a white image-preview outer frame; the apparent inner titlebar in that screenshot belongs to the image pixels.

Reproduction uses the existing ordinary `AgentPanelSessionTest` and `MainWindowLayoutTest` drivers with owned temporary SQLite data, synthetic completed receipts and no real tool/model/task execution. The five-session fixture has80 messages/session, the latest40 displayed, and12 completed4KiB receipts per assistant. The twenty-session fixture has8 rich-text messages/session without tools. Do not generalize these timings to the user's unmeasured database or all hardware.

## Measured cause and change

The original current-page-plus-two-dormant LRU evicted the first page during a five-session rotation. A new same-object assertion failed: `retained=0`, return468.386ms, including first paint472.899ms. The prior phase run measured approximately296ms message/control projection,73ms Markdown layout,44ms local read and25ms eviction on this return. Warm two-session return was62.860ms, with restorePage itself0.143ms; authoritative local reads dominated the remaining warm time. No remote transport is involved.

The cache now retains up to20 UI pages, including the active page, with a256MiB **estimated inactive-page cost** budget and LRU eviction. The estimate includes page source and shaped text, QWidget/style overhead, MarkdownLabel current/probe costs, collapsed ToolCard raw strings, SubAgent text, answers/indexes, decoded QLabel pixmaps and pending thumbnail reservations. Typed raw-source costs are sampled while active; dormant object traversal uses PageState's QPointer roots. Saved pages are re-sampled at admissions so late images count. Estimates saturate beyond1GiB rather than allowing extreme reservations to wrap.

This is not a process-RAM hard limit. Qt/global image and shaped-layout caches, allocator retention and paused playback buffers are outside exact page accounting. Heavy pages can be released before20. Releasing a page does not imply Private Bytes immediately falls by its estimated cost.

The same latest-page read, anchor/shape/completed-receipt validation, background reconciliation and owner/permission controls remain. The message fingerprint from each queried immutable snapshot is reused for validation and append within that read, avoiding the measured duplicate hash pass. It is never reused across authoritative reads.

## Results

Private evidence: `.cache/desktop-switch-image-20261201/`, including `baseline/`, `lru-red/`, `candidate1/`, `candidate2/` and `package/`. Input hashes are in `candidate2/source-inputs.json`; the build lane's Git HEAD remains5ec with explicit Root source overlays, not the final source identity by itself.

| Owned native case | Before | After |
| --- | ---: | ---: |
| Five rich sessions: return |468.386ms, original destroyed |71.084ms, original reused |
| Five rich sessions: return plus paint |472.899ms |74.066ms |
| Two rich sessions: warm return |62.860ms |59.274ms |
| Twenty light sessions: return / plus paint | Not measured |3.452ms /5.799ms |

Windows process Private Bytes, reported by the actual test process:

- Five rich sessions, old3-page cache:84,807,680→308,752,384 bytes (delta223,944,704).
- Five rich sessions, new cache:100,626,432→441,942,016 bytes (delta341,315,584); four inactive pages estimated177,066,944 bytes. This deliberately retains more controls for faster reuse, at a larger memory cost.
- Twenty light sessions:116,862,976→126,324,736 bytes (delta9,461,760, about9MiB); nineteen inactive pages estimated7,124,392 bytes.

Absolute starting heaps differ between isolated runs. These are measured fixture deltas, not per-session memory guarantees.

Windows verification through the official `run-tests-windows.ps1` wrapper:

- MarkdownView full suite:36 pass,0 fail, including owned-page-only costs, static strings, late actual-DPR pixmaps, extreme reservations, deleted roots and consumed state.
- Local session regressions:15 pass,0 fail, including five rich/twenty light same-object reuse, twenty-first-page LRU release, draft retention, budget-pressure release, canceled late callback, background messages, cleared history, changed completed receipts, quotes and failure notices.
- Preview/actual sidebar-click regressions:16 pass,0 fail. Real MainWindow mouse selection A→B→C→A returned in74.844ms, first paint78.945ms. Existing owned captures were inspected.
- Normal App build/deploy passed26.294s; PE gate resolved116 imports for3 binaries and Qt plugins. Final portable staging and actual extracted ZIP both passed bare-PATH startup/path/PID/loaded-module identity checks (1.501s/1.498s). All84 extracted payload files matched staging. Exact App SHA256: `094a43fb6a07b103b972645bb0317ad37cc0cd2e195fdd7c01cf5a94dd3bcac9`; private ZIP SHA256: `0dd5b8c54c2682776ce0f322ab60f14dbbfa407dcffd62bca5aaaabc89921b7f`. Receipts bind the source inputs; no public asset was replaced.

The pending-media budget test reserves300MiB without allocating a giant image or reading a user file. It proves inactive-page eviction and context-bound callback cancellation; it is not a real media-loader throughput test. The estimator's first high-DPI test expected source pixmap dimensions, but QLabel had retained a smaller display-DPR pixmap. The assertion was corrected to the actual retained physical allocation; that failure is preserved under `candidate1/`.

## Image frame

The old outer frame pixel was `#737373`; the new white-frame assertion failed before the change. Only ImagePreviewDialog's shell is now white at its existing frame width. The QLabel viewport fills the exact previous opaque/alpha backing before custom source-pixel painting. Viewport dimensions, source image, resize/zoom/pan, native window identity and animation endpoints are unchanged. This does not add a new shadow or change Task styling.

The same native cases now verify the white border, original backing and source equality, high-DPI resize, zoom/pan/reset, precise wheel behavior, continuous close at quantized/constant geometry, one visible native preview and unchanged conversation background. Actual fit/zoom/closing frames were inspected.

Mac independently verified exact `7c7e79c1` afterward: normal arm64/minimum14.4 Release build passed30.230s; Cocoa cache regressions15/0 and image/sidebar regressions16/0; offscreen Markdown full suite36/0. Normal owned-profile App `--smoke` passed3.755s, SHA256 `a9b08de8919780f18beb5e5456d5d78aec2fd13d5ecd481cf1f6b0b283cf5812`. Mac measured five-rich-page return72.497ms (paint75.278ms), twenty-light-page return3.252ms (paint6.416ms), and real owned-sidebar click84.034ms (paint88.490ms). Its private-memory counter returned-1, so no Mac RAM claim is made.

The Cocoa Markdown full suite did not finish: the existing ActionPopup outside-press slot remained inside its nested native event loop, and the owned fixture was stopped after121.198s with logs/sample retained. The preserved186 binary also failed to return from that same Cocoa slot within12s. This boundary is not counted as a passing native Markdown suite; the offscreen full suite and the separately named Cocoa cache/image suites passed. No menu product code was changed to explain away the result. See the [Mac consumer record](2026-12-01-mac-desktop-cache-image-consumer.md).

Root verified the296,756-byte proof ZIP SHA256 `42dd3fc36270f82702d35e866ea0697bc0e14745d4ecd8b706a9176266525138`, all20 internal manifest entries and all11 source hashes against the committed Git blobs, then inspected the three selected owned/synthetic images. No actual user account switching or installed-product acceptance is claimed.
