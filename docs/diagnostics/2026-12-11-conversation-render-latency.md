# IM / Creator rendering latency, Windows, 2026-12-11

## Request and observed boundary

The user reports recurring IM/Creator stutter, supplied a 42.9s, 3024×1964,
30fps Mac recording, and explicitly rejected 300ms of perceived UI blocking.
The current scope is to diagnose and improve the existing architecture before
deciding whether to replace its drawing engine. No Skia dependency was added.

The recording was inspected in overview and denser entry/scroll frame sheets.
It shows repeated IM conversation switches and scrolling; entry can briefly
show the header/tool summary before ordinary body context appears. The recording
does not establish application FPS, source commit, CPU stack or a Creator trace.
No user window, account data or clipboard was controlled/read for this task.

Windows reproduction uses production panels, MainWindow, the ordinary App/Fake
SDK receive path and owned SQLite stores. Local Creator has 80 completed owners,
each with text/tool/text parts: the first 40 owners produce 120 visible-list
items, then a genuine older-page request reaches 80/240. The rich variant has
20 table rows and 50 code lines per owner. IM has deterministic timestamps and
80 text + 80 completed-tool messages per peer. Its ChatState was populated by
the owned receive fixture: this is **render-cold entry, not cold-disk history I/O**.

Baseline UI source is `4d216ddc14a6e8d0727a68ea7dbf0754e008e94b`.
Diagnostic source/test overlays and binary hashes are inventoried under
`.cache/conversation-latency-20261211/`; registered-run receipts are in
`.cache/core-stream-failure-20261208/latency-*.json`. An overlaid consumer is
not claimed to be an exact unmodified checkout of its recorded HEAD.

## What was measured

* First target-owner body **paint completion**, measured after QApplication
  returns from that Paint event. This precedes compositor presentation and
  does not count an old owner's remaining widget as the new first screen.
* Full fetched-page projection readiness. This includes offscreen owners and
  is separate from first screen and continuous GUI unresponsiveness.
* GUI timer gaps, with an idle control. Windows' approximately 16ms idle floor
  is retained; these are not frame intervals or FPS.
* Main GUI thread user+kernel CPU via GetThreadTimes. Observed accounting is
  quantized in approximately 15.625ms steps; the microsecond unit is not a
  claim of microsecond CPU-accounting precision.
* A separate input-stress run posts from a diagnostic thread and sends Period
  key events through the real owned Qt composer. Phase/session checks discard
  obsolete deliveries. Reported latency is GUI queue delivery/handler time,
  **not physical keyboard, IME or end-to-end display latency**. Text insertion
  is verified; no prompt is sent and no model/tool is executed.

Before/after use the same corrected harness and input data. The final baseline
also includes the small argument-lifetime safety fix below, avoiding undefined
behavior during disclosure in the performance comparison. There is one paired
run per condition; numbers are observations, not statistical device-wide claims.

## Evidence and changes

1. Closed tool cards constructed their four field sections before anyone opened
   them. Forty three-part Creator owners produced 1,637 widgets. Fields now
   materialize only for an explicitly opened member; metadata remains cheap.
   An expanded retained page still obtains full geometry while hidden. Guards
   and message callbacks set before materialization are adopted by new labels.
   Local/remote source controls failed with one field tree where zero was
   required; the changed controls also verify selected real-part reads and
   retained selection/widget identity after closing/reopening.
2. An incoming fixed column was known before the text child joined its layout,
   but initial height was measured at QWidget's temporary narrow default width.
   Seed the known inner width after parsing and before the first measurement.
   The independent cold-row control changed from two layout-cache misses to one.
   Outgoing compact sizing and media-caption width policies are preserved.
3. One painted-layout return path omitted the font key used by lookup and all
   other return paths. A painted A→B→A width cycle missed three times rather
   than twice. Matching the existing font key restores reuse, while changing
   fonts still requires a distinct layout. Source/width/note identity checks
   remain intact.
4. Local timestamp refresh cleared and restored the same final note, and an
   atomic historical owner temporarily stamped intermediate fragments. Both
   invalidate text geometry. Local now follows the remote host's direct final
   assignment policy. An ephemeral session/generation/message projection scope
   flushes the real final tail once; it is not saved with a retained page.
   Actual source-fixture REDs observed a non-tail assignment and two unchanged
   completion transitions; both must now be zero. The completion control still
   performs its canonical worker read.
5. The cold callback unconditionally constructed six owners before yielding,
   whereas later fills already had a GUI work budget. Cold projection now
   starts with the latest complete owner, admits at most six within that same
   budget, and leaves the remainder in the existing canonical read/fill queue.
   Raw 40-row reads, 150-message preparation, fresh delayed reads and source
   fences are unchanged. An owned 10ms row-admission delay gave a real six-vs-one
   scheduling RED; the updated case retains the latest row pointer, completes
   all 40 owners, and preserves its bottom coordinate within 1px. Initial count
   tests intentionally assert a complete latest prefix of 1..6, rather than a
   hardware-dependent exact six; final 40/80/empty-page/anchor/clear controls stay.

One candidate exposed an additional real reentrant lifetime bug. A member's
part-ID argument referenced the card's run vector; its callback synchronously
replaced that vector and then used the argument again. Registered-wrapper CDB
and the executable link map located the string copy in the local member callback.
A deterministic control read `replacement-part-3` instead of `original-part-3`.
Copy the original ID and expanded flag before entering the callback. Original
access violations, debugger output, map and failed controls are preserved.

## Paired observations

Quiet native Windows runs, milliseconds unless stated otherwise:

| Operation / measure | Before | After |
|---|---:|---:|
| Creator ordinary: first body paint | 50.4 | 29.2 |
| Creator ordinary: all first 40 owners ready | 322.8 | 168.5 |
| Creator rich: first body paint | 77.2 | 38.8 |
| Creator rich: all first 40 owners ready | 437.3 | 291.7 |
| Creator rich: GUI CPU for cold projection | 406.3 | 234.4 |
| Creator rich: largest cold GUI timer gap | 54.3 | 18.7 |
| Creator cold widgets / list items | 1637 / 120 | 917 / 120 |
| Creator rich: older 40 owners fully ready | 420.6 | 279.2 |
| IM: first target body paint | 23.8 | 11.5 |
| IM: initial window projection + fixed 16ms settle | 194.0 | 140.4 |
| IM: cold widgets / tool rows | 1262 / 15 | 992 / 15 |

Separate rich input-stress pair: first body paint **81.0→35.0ms**; largest
observed GUI input delivery **50.5→14.1ms**. All 21/21 before and 15/15 after
delivered keypresses inserted text. Full-40 readiness was still **448.0→306.2ms**;
the after run processed 15 inputs during that interval. Older-page delivery
maximum was **20.4→16.6ms**. This demonstrates interleaving in this owned Windows
scenario; it is not permission to label 300ms an acceptable UI freeze.

Qt RHI D3D11 composition was separately enabled in a native control, with a real
GPU adapter confirmed. The body backing paint engine remained Raster. Matching
earlier controls gave ordinary full-ready 331→349ms and rich 447→460ms for RHI
off/on, so composition alone did not remove this CPU work. This did **not** test
Skia GPU drawing or establish that a different renderer cannot help.

## Validation and retained boundaries

Normal `maichat` build/deployment/PE validation passed. On the candidate overlay,
Creator shared-row controls passed 21/0, shared Row 65/0/1 (existing opt-in image
skip), Remote history 47/0, Local source controls 7/0, cache/history 20/0,
MainWindow related IM controls 18/0, MarkdownLabel 15/0, MarkdownView 39/0 and
MarkdownLayout 27/0. These are separate runs, not one simultaneous test suite.
The final committed-source build and receipts are recorded separately from
diagnostic overlays; no installable package is delivered by this checkpoint.

Expanded permission/question QA initially failed three existing cases on both
the candidate and the original 4d UI (with only the part-ID lifetime safety fix).
Two fixtures used removed labels/one-level details, and checked state before
canonical asynchronous page readiness. They now observe real approval controls,
open the actual member and wait for the correct page. The old question gutter
expectation also used 48px rather than the existing shared-row 28px. With these
fixture corrections, the related ready-page QA passed 12/0 including setup and
cleanup (`latency-qa-ready2`). One intermediate candidate run retained a real
test failure from expecting exactly six owners despite the new time budget;
the first exact merged-source cache run also retained a fixed-six lower bound
after a gesture (19/1). Both scheduling expectations now use the admitted
initial prefix; latest-prefix, page bounds and final authoritative metadata
assertions are retained. The scroll-anchor fixture waits for its actual anchor
owner rather than assuming that owner fits the initial time slice.

The third original case, `pendingQuestionIsRestoredOnlyInItsSession`, remains
unchanged and unresolved: it answers immediately on a restored page and blocks
the GUI in `waitIdle` before canonical asynchronous restoration has completed.
The original 4d UI also timed out under the same fixture (30s watchdog; the
first candidate run reached the original 300s watchdog). This is a retained
baseline race/control failure, not a claim that normal immediate answering is
safe or that permission/question regressions are universally green. A separate
ready-page A/B/A case verifies the original pending-question ID and real answer;
it does not replace or erase the failing immediate-answer case.

Final verification removed all diagnostic source overlays and the owned input
probe header from the reused consumer. Normal App build/deployment/PE checks
passed at merged source `85a3c5c4917beb68c1074eb66e5e66bb3c1304a8`:
`maichat.exe` 191,829,504 bytes, SHA256
`5a81e0164f955ba58cf3aa62432a66a55efadd85006b5bbe513bd12014ee0684`.
Creator/Row/Remote exact-source runs passed 21/0, 65/0/1 opt-in skip and 47/0.
After the paging-fixture correction, source
`bd241ce7846c530095dfc8f67743c223f95b884f` changes only tests/documentation;
all six product file blobs remain identical. Rebuilt Local and session tests
then passed Local 7/0, cache/history 20/0 and ready-page QA 12/0. IM 18/0,
MarkdownLabel 15/0, MarkdownView 39/0 and MarkdownLayout 27/0 also passed.
These receipts are `latency-exact-*`; the task-local `final-evidence.json`
records source IDs, binary hashes and product blob equality. No test probes
remain in tracked consumer sources, and unrelated Qt/skill work was preserved.

Owned HWND-only IM and rich Creator recordings were captured and their frames
inspected. They use fake source content and synthetic wheel/key events. The
initial recording wait and idle baseline are explicit; recording timings are
excluded from all tables. The supplied user recording and derived frames stay
in task-local evidence, not this repository or a public release.

Invalid attempts remain: first timing with coarse QTest polling,
RHI debug log saturation, an unwired first-paint hook returning -1, and the
first debugger launch without the registered plugin environment. These are not
product passes. A visibility-based lazy candidate broke pre-expanded hidden-row
geometry; the final version uses explicit disclosure intent and the original
hidden-row paging control remains. Five old receipt fixtures expected field
labels before opening; they now assert zero before opening, then retain the
same real-member interaction, bounded output and stored-byte checks. The first
lazy candidate AV is a product lifetime failure and was fixed before acceptance.
Speculative short-page movement was tested rather
than patched: the slow-owner latest-coordinate control passed, so no new
alignment policy or MarkdownView API was introduced.

Remaining limits are material: hundreds of widgets still exist, a single large
owner remains atomic, cold-disk IM reads/live incoming traffic were not covered
by the render-cold IM pair, and the actual user's Mac process was not sampled
or updated. This is a measured first optimization checkpoint, **not closure of
the overall stutter report or the earlier expanded-card blank-area report**.
No version, tag, release asset, user App, or Android installation changed.

## Chromium / engine assessment

Chromium's useful lesson here is separating layout, paint, invalidation and
composition, reusing valid artifacts and skipping work that real changes do
not require. The fixes above address actual unnecessary main-thread work with
the existing renderer. IM and Creator still have distinct outer list/layout
containers despite sharing message rows. A future unified visible-area list and
incremental geometry design remains worth evaluating; Skia adoption requires
its own same-workload prototype including selection, CJK, IME, accessibility,
media and lifetime behavior. No claim of that rewrite's benefit is made here.

References: [Qt backing store](https://doc.qt.io/qt-6/qbackingstore.html),
[Qt RHI widget](https://doc.qt.io/qt-6/qrhiwidget.html),
[Chromium RenderingNG architecture](https://developer.chrome.com/docs/chromium/renderingng-architecture).
