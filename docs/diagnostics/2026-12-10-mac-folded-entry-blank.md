# Mac folded-tool entry blank, 2026-12-10

User screenshot09:20: ordinary private IM opens with a large white region above a collapsed Shell4 summary; user confirms one older-direction scroll makes text appear in that region. Expect already-local readable context on entry, no mandatory wheel to repair it. Do not equate this with prior sparse-conversation gap fix. Two hypotheses remain separate: existing mounted text fails first paint vs raw initial window consists mostly of collapsed tools and context is not mounted yet.

Readonly /Applications Info/EXE confirms5.0.8/77ac493d… matching formal22ea artifact; libproc resolves actual PID59620 to /Applications/MaiChat.app/Contents/MacOS/MaiChat. User app/window/account data untouched. Source60e3d463. Product scope MainWindow.h/cpp/tests only, collaborator acknowledged single writer. No release overwrite or version change.

Owned actual MainWindow/App/local SQLite+Fake IM controls seed a known long Markdown context then canonical tool run4 or100, await authoritative reducer before entry. Before any scroll or grab, record raw/rendered/group count, mounted known body, actual Paint count, viewport/row rect and range. Inject one real wheel and record same facts; screenshots only self-owned offscreen. Do not assert repaint root cause from user symptom alone.

## Actual RED and diagnosis

The first fixture used owner=owned-entry while its canonical tool frames were addressed to owner; tools were correctly rejected (raw1 instead of5). This setup failure is retained, not a product RED. Corrected only the owned fixture identity.

Preloaded4-tool positive control: raw5/rows5, known body mounted=true/Paint1 before any wheel, rect(28,-90,1048,775), viewport1118x771, range/value120/120. Thus not every4-tool entry is a repaint failure. Preloaded100-tool case: raw101/rows30/group1/range0, body absent/Paint0; real wheel gives raw101/rows101/body/Paint1.

Decisive same4-tool controlled local SQLite page: populate body in owned DB after startup; hold the existing owned query pool; enter with4 tool cards, then release the real initial history read. Authoritative callback gives raw5 but UI remains4rows/group1/range0 and body is absent/Paint0; one real wheel then gives5rows/mounted/Paint1/range120. No raw-count change on wheel. Actual baseline screenshots match the reported blank-above-Shell4 shape. Both before/after images inspected.

Exact chain: initial4<=synchronous6 has no remaining initial-fill callback; later local DB page appends an older body to ChatState, but applyIncrementalMessageUpdate skips indices before firstKeptIndex. That older body never gets a widget until an explicit older-history gesture invokes prependRenderWindow. This is missing presentation, not proven Cocoa paint loss.

## Narrow implementation

MainWindow.cpp/h only: reuse a single scheduled local-window fill from entry and incremental publication. Keep synchronous entry<=6 widgets and asynchronous batches<=6 with16ms yield. Capture render generation/peer/user revision; old A callbacks cannot clear new B/A pending flag, and a newer history gesture or active history request cancels stale entry work. Reuse prependRenderWindow keepViewport and original bottom-follow/anchor behavior; never replace body/actions or add a new worker/history transport.

After the ordinary30 raw-widget window, only extend already-loaded local presentation when its actual content is shorter than the viewport and following latest. Search group membership first: if all remaining older members only belong to an already-visible collapsed run, stop instead of constructing all hidden cards. A pure100-tool case is therefore30 widgets/one summary100, not100 widgets. No extra DB/SDK reads were added; deeper not-yet-loaded DB history keeps existing scroll-intent pagination.

First GREEN attempt fixed late4 but sampled the100 case at500ms while84 widgets were still in the bounded asynchronous fill;4pass/1fail retained. Final oracle observes up to2s further without wheel/repaint before recording entry, rather than using a mid-fill frame as completed entry. This is a bounded readiness control, not a claimed latency benchmark. readyMs includes explicit sampling waits; do not report it as rendering CPU or real-user latency. Separate constructor assertion keeps synchronous<=6.

Existing folded-history fixture previously happened to catch transient30 before injecting its wheel; now requires actual context to be mounted before that gesture. Final115-row/one-collapsed-group assertion retained. The30-widget assertion moved to the pure-tool case where extra visible context genuinely does not exist. Other plain-text30-window and history-anchor controls remain unchanged.

## Final local result

Normal reused Release/OFFOFF maichat + two widget targets build/link/post-build0. Same final binary selected MainWindow18pass/0fail (12.660s), common row59pass/0fail/1 original opt-in file-reference image skip (2.429s); QtTest counts include setup/cleanup. New4 data controls all pass, including real SQLite late4, preloaded100 with readable context, pure100 hidden-widget cap30 and preloaded4 paint positive. Constructor<=6 and no-wheel mounted/visible/Paint>0 are hard assertions.

Existing sparse A/B/A gaps22, history anchor396→396, deferred peer-switch actual Paint tail609 stable, old folded final115/group1/collapsed, captions/time, activity and composer resize all pass. Final source changes only MainWindow.h/cpp, one test file and this diagnosis; no MarkdownLabel/shared row/App/DB/Core/mobile/SDK/protocol changes.

Viewed actual owned before/after entry screenshots at1512x982 under entry-late-red-shots and entry-final-shots: initial blank plus collapsedShell4 matches the shape; fixed pre-wheel image contains real known Markdown paragraphs above the same folded summary. Capture is after the no-input Paint/mount assertions, so grab cannot manufacture that assertion's first paint. These are offscreen controls, not native Cocoa/real-user-session acceptance. No user desktop/real chat/clipboard/model requests, no app restart/installation and no version/release asset changes.

Raw initial setup failures, decisive REDs, intermediate500ms partial-fill failure, final18/0+59/0/1 and source images retained in task cache. Current user5.0.8 remains unchanged; this is a source checkpoint for independent Windows review and a later coordinated new package.
