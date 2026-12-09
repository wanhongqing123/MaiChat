# Mac 5.0.7 message layout regression

## Reproduction and expectation

User actual /Applications 5.0.7 PID48301, EXE c8db9f78… (manual update). Do not control this window or read account messages. Screenshots supplied 2026-12-09: (1) enter ordinary private IM with a short local conversation: large blank beneath latest; expect latest adjacent to composer with normal timeline padding, including peer reentry. (2) Creator outgoing short Chinese text “旧分支先留着吧”: timestamp wraps despite ample width; expect same painted line if it fits. (3) outgoing image with caption: timestamp floats bottom-right far from caption; expect time directly after caption in the common row.

Owned tests use fake IM/local state and actual MainWindow/common row; no SDK server history, real account, clipboard, model request or user window. Before product edits, collect failing geometry assertions. Shared row/Markdown scope sent to Windows owner; MainWindow/App/DB scope explicitly released.

## Evidence and narrow repair

Baseline owned MainWindow sparse private entry: gap545px, range0. Its tail stretch consumes unused viewport; bottom alignment plus a zero-height sentinel retains existing incremental insertion indices and places spare area before the rows. Final initial/reentry A/B/A gap22px.

Caption baseline FAIL: source has a caption but its time is a separate right-aligned QLabel. Caption now uses the same text trailing note (also late caption and permission transitions); media/body/source binding remain. Existing no-caption video/voice still have their time inside bubble.

Short-message baseline initially passed when timestamp supplied during construction. Exact Creator call chain AgentChatPanel::refreshMessageTimestamp clears row stamps then assigns the final fragment time after creation. Same sequence in actual common row gives 12/12 font/preset failures: standard width112/height52 versus wide line26. setTimestamp changed note but did not remeasure compact bubble. Reapplying existing available-width calculation fixes this without replacing body, rebinding actions or changing Markdown parser/cache. Initial GREEN all12 one-line; static initial-time positive control retained in original tests.

First broader row run57pass/2fail/1environmentSkip: two existing attachment fixture expectations demanded the old separate QLabel for real captions; updated to require same body/time and retain all attachment/lease checks. First MainWindow focus8pass/1fail: folded-tool fixture expected initial30 while asynchronous live tool inserts still publishing, actual106. Rebuilt both original product files from HEAD in same build and reran original folded fixture: same106/30 failure. Restored exact edited bytes afterward. Fixture now awaits authoritative110 local messages before appending5 tails/opening window; no product reducer/history change. Raw failures and baseline build/results remain under .cache/mac-local-history-20261209/layout-baseline-control.

## Final local verification

Same reused Release/OFFOFF build: maichat + conversation_message_view_test + main_window_layout_test build/link/post-build exit0. No new dependencies, App/DB/Markdown/Core/iOS/Android production changes. Final common row QtTest59pass/0fail/1 opt-in native file-reference capture skip (2406ms); selected MainWindow14pass/0fail (7663ms). Counts include QtTest setup/cleanup. Original audio manual resume/late-warm, attachment identity/ABA/permission/selection/horizontal-offset tests remain and passed. MainWindow covers sparse A/B/A, empty page, deferred older-fill paint stability, history prefetch anchor396→396, folded run30→115 with original assertions, compact text, image/video/file containment across Paint, activity tail and composer resizing.

Viewed owned offscreen screenshots short-time.png, caption-time.png, sparse-a.png plus attachments-with-internal-time.png under task layout-shots: short Chinese time appears immediately after text on one line; image caption has inline time; latest sparse row is22px above viewport bottom. These are self-created widget captures, not screenshots/control of the user's desktop. Source changes are not an installed upgrade: actual user App stays5.0.7/PID48301. No GUI/smoke/install/restart and no existing release assets/tag changed.

All initial failures retained, including original row caption expectations and async folded baseline failure; final green does not rewrite those runs. Two temporary product-source backup copies used only for baseline control are removed after byte restoration, hashes retained in cleanup.json. Original logs/screenshots/evidence are retained.
