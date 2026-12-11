# Conversation visible-line work, Windows, 2026-12-11

The user requested continuation of the current IM/Creator performance work.
Baseline is `2740bfa007bc238c17b2712255a01ff1f209cba3`, following the earlier
first-screen/input checkpoint. This work uses owned Qt panels and stores;
it does not inspect or modify the user's running App, data or release assets.

## Reproductions and changes

1. **Unused natural-height query.** MarkdownView queried a nested widget's
   natural `sizeHint()` before querying its supported height at the actual
   column width, then discarded the former. A counting HFW widget observed one
   unnecessary natural query when a sibling changed (expected zero). Query HFW
   first and fall back to the natural hint only when it is unsupported/negative.
   The control also preserves negative-HFW fallback and explicit fixed-height
   clamping. Existing minimum/maximum/wrapping controls remain intact. This
   removes real redundant work; noisy whole-page measurements do not establish
   a separate user-visible speedup from this change alone.

2. **Screen clipping did not bound code-line processing.** Each code line is
   its own text run, but the paint admission test used the entire code block's
   rectangle for every line. A 20px slice halfway down 100 code lines therefore
   sent 100 text draws (200 with selection) to a recording paint engine before
   raster clipping could discard pixels. Also, the existing QTextLayout call
   omitted its explicit clip argument.

   Cull each code run by its own vertical span and the code viewport's
   horizontal span. The latter preserves long-line horizontal scrolling beyond
   the original run width. Pass the requested clip, intersected with the code
   viewport when appropriate, to QTextLayout in painter coordinates. The first
   clip-only candidate still processed 51/102 draws and failed the same test;
   the final run-level admission and line clip pass the <=6-draw bound.
   Translated origin, a 40px code offset, ordinary and selected text are covered.
   A real raster comparison renders the full source and crops it, then requires
   exact pixel equality with the directly clipped render. All 100 source lines
   and full selection/copy text remain present. This does not truncate history
   or replace the rendering engine.

## Cost evidence and rejected experiment

With the same owned rich workload (40 owners / 120 items, 20 table rows and
50 code lines per rich owner), a profiling run measured 120 Row constructions
at 99.828ms aggregate; 16 container layouts at 71.113ms; 14 boundary scans at
6.703ms. Parsing took 2.112ms for 80 bodies and is nested in Row construction;
these spans must not be added as independent totals. Profiling/logging affects
timing and these are not measurements of the user's Mac process.

An independent glyph-retention experiment enabled the existing QTextLayout
glyph cache. It did not satisfy the owned 200ms GUI-CPU budget for the fixed
approximately 3.2s scroll: one before/after observation was 359.375/406.250ms.
Private-memory snapshots after scrolling were 165,126,144/177,803,264 bytes.
This single pair is not a statistical slowdown claim; it supplies no demonstrated
benefit and costs about 12.1MiB more private memory in this fixture. The change
was removed. No persistent glyph-cache change, new library or GPU backend is
included in the final source.

## Matched scroll observations

The final clipping comparison uses three runs on each side, native Windows,
the same test overlay and synthetic wheel path, RHI disabled, no typing injector
and no phase-profiler logging. The timer-driven requested replay is the same;
Qt timer/event coalescing under load means delivered wheel-event counts are not
asserted equal. Both sides include the HFW-only change, isolating
the clipping change. Layout source hashes, test overlay hashes and executable
hashes are recorded with the paired inputs/registered receipts. CPU uses
GetThreadTimes (observed approximately 15.625ms accounting steps).

The ordinary rich fixture puts 50 code lines in each rich owner. It did **not**
show a consistent timing improvement: median scroll CPU was 312.5/328.1ms;
individual ranges were 265.6–437.5/218.8–359.4ms. First-paint medians were
34.8/39.8ms, and full-page readiness 302.1/295.9ms. These results are retained
rather than claiming that ordinary pages are now uniformly faster.

A separate long-code fixture changes only the latest owner in each owned
session to 1,000 code lines; all other messages stay ordinary. It keeps 40
owners / 120 items and 917 widgets. Before/after three-run medians:

| Measure | Before | After |
|---|---:|---:|
| Scroll wall interval | 3.191s | 3.193s |
| GUI CPU during that interval | 2,953.1ms | 421.9ms |
| First target-body paint completion | 82.3ms | 72.2ms |
| Full first-page readiness | 317.6ms | 202.0ms |
| Largest GUI timer gap | 21.0ms | 19.4ms |
| Private-memory snapshot after scrolling | 131,846,144B | 131,620,864B |

All six long-code runs passed their cold/scroll controls. CPU ranges were
2,875.0–3,015.6ms before and 375.0–468.8ms after. The synthetic long-message
benefit is substantial, but it is not the user's actual Mac case, a general
FPS improvement or proof that ordinary-page stutter is closed. First paint
and full-page readiness still exceed a single display frame; one owner remains
atomic. The source content, item count and widget count were not reduced.

An owned HWND-only, five-second recording was inspected in frame sheets after
the fix. A test-only gate synchronizes capture with the actual long-code scroll;
the source stays visible through the upward/downward replay and the composer
remains in place. Its timing is excluded from performance results. The earlier
ungated capture ended prematurely and a shorter attempt captured only setup;
both remain as unaccepted attempts. The accepted recording has encoder/test
exit zero, an empty encoder error log and a verified 5.000s duration.

## Evidence handling and boundaries

Task evidence is under `.cache/conversation-latency2-20261211/`; registered-run
build/test receipts are `.cache/core-stream-failure-20261208/latency2-*.json`.
Source overlays are explicitly diagnostic until final committed-source checks.
The initial HFW after-runs accidentally reused the baseline executable because
PowerShell copying preserved an older source timestamp. Identical binary hashes
and Ninja's no-work receipt exposed this; those runs are excluded as candidate
performance evidence. Rewriting the scoped input forced a verified rebuild.

Other retained attempts include a diagnostic Psapi include-order build failure,
an invalid test offset initializer, a concurrent profiler launch rejected by
the registered log-file lock, and one full diagnostic run's older-page readiness
timeout after scrolling. The latter remains unrooted; it is not silently called
a product pass or attributed to the log collision. The original failing log is
preserved. The final comparison limits itself to the owned cold/scroll phases;
separate ordinary history/anchor/cache controls retain their full assertions.

The first committed-source IM regression run retained a 17/1 failure: the
single-tool fixture sampled its field-label map once immediately after opening,
before the asynchronous output read completed. It now re-reads visible labels
while awaiting the same exact command, working directory and output assertions;
no product field-loading or protocol behavior changes. The failed run remains
`latency2-exact-im`, separate from the subsequent corrected-fixture run.

The original immediate-answer baseline timeout documented in the first report
is also unchanged. No claim is made that the complete stutter report, actual
Mac input/display timing or all pre-existing failures are resolved. Synthetic
wheel replay and GUI-thread CPU are not hardware input-to-display FPS. A new
Skia/unified-list design remains outside this narrow fix.

## Final committed-source verification

Product commit `a501a13dd6769d9e1f018d1545fe04fde0ea13d1` was consumed into
the reused Windows build after removing all diagnostic source overlays and the
owned input-probe header. Normal `maichat` build/deployment/PE validation passed.
Exact-source results: MarkdownView 40/0, MarkdownLabel 15/0, MarkdownLayout 29/0,
Creator shared Row 21/0, message Row 65/0/1 existing opt-in image skip, Remote
history 47/0 and Creator history/cache 20/0. These are separate registered runs.

The asynchronous-field fixture correction is test/doc-only commit
`b8320d3ca179d8b3103a8ee91a019a70fc9cea19`; product source blobs stay identical.
Normal App/IM-test rebuild passed there, followed by IM 18/0 and ready-page
question/permission controls 12/0. Final `maichat.exe` is 191,829,504B, SHA256
`68b4b682bb98b4066d2095d4f25a8d83374cf5381e44a246f3a69e2a9de9c0da`.
`latency2-exact-*` and `latency2-exact2-*` receipts retain exact source/binary
identities; task-local `final-evidence.json` lists the individual results.
The consumer has no tracked diagnostic overlays. Unrelated skill and Qt work
was preserved. No version, installation, package or public-release asset changed.
