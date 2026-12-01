# Mac popup outline consumer verification

2026-12-01. Source `7909fe9932ba1c02e46f1d7786f0aef1261f6ad4`, parent `56367683a3c2629ba159ad4c133f78916a9d2055`. macOS27.2 arm64, Qt6.12.0, normal Release/min14.4. Root remains sole Desktop product writer; no Mac product patch.

## Operation and expected result

Open existing application message/action/plus/model/permission popups, confirm/input and file/media previews. Inspect the painted outer edge at zoom1→2→1, verify it stays pale (#dedede), with white panel body and original control focus, media backing and action handlers. Cancel/Return/Escape, draft/owner behavior, file resizing and original media controls must remain functional. Use owned temporary HOME/databases, fake clients and synthetic media only, never the real account/store or real tasks.

The received review ZIP was587809B/SHA256 `3887dddb53b45ef50b63306d535f07d0b64f7b01d4faafe5031c7893c42d3dd9`. All30 manifest paths matched parent SHA, committed after blobs, packaged after bytes and both exact checkouts; after verification they still matched. Core/iOS/Android unchanged from7c. Existing7c normal App and three bound consumers were CoW-preserved before this round; other cached executables were additionally preserved without claiming all had7c binding. Formal changed C++/headers were hash-checked then touched before normal build to avoid stale timestamps.

Normal App plus16 related targets built exit0/43.780s (PID65849). Ordinary App isolated `--smoke` exit0/3.364s (PID73893), fresh owned HOME, network/user-App-data reads denied. Exe SHA256 `a8e2fd92290cc3adecfa3199676184dbe7205f5d0c4f25f96bbef81ddb27f459`, unchanged through smoke. This is the normal build-cache App, not a newly staged distribution/ZIP; no installed user App was replaced or stopped.

## Cocoa component results

All executed sequentially with fresh owned HOME/TMPDIR and normal, unchanged test binaries. Durations include process startup.

| Fixture | Exit | Seconds | Qt result |
| --- | --- | --- | --- |
| UiZoom | 0 | 6.682 | Totals: 27 passed, 0 failed, 0 skipped, 0 blacklisted, 4506ms |
| confirm | 0 | 1.717 | Totals: 7 passed, 0 failed, 0 skipped, 0 blacklisted, 44ms |
| input | 0 | 1.818 | Totals: 7 passed, 0 failed, 0 skipped, 0 blacklisted, 173ms |
| file | 0 | 2.441 | Totals: 25 passed, 0 failed, 0 skipped, 0 blacklisted, 758ms |
| PDF | 0 | 0.495 | Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted, 3ms |
| PDF-password | 1 | 9.873 | Totals: 3 passed, 1 failed, 0 skipped, 0 blacklisted, 9348ms |
| local-menus | 0 | 3.61 | Totals: 7 passed, 0 failed, 0 skipped, 0 blacklisted, 1941ms |
| Main-menus | 1 | 19.047 | Totals: 6 passed, 1 failed, 0 skipped, 0 blacklisted, 17308ms |
| remote-config | 0 | 2.187 | Totals: 6 passed, 0 failed, 0 skipped, 0 blacklisted, 465ms |
| remote-reply | 0 | 2.146 | Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted, 423ms |
| video | 3 | 32.575 | Totals: 5 passed, 3 failed, 0 skipped, 0 blacklisted, 30916ms |
| music | 0 | 1.182 | Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted, 514ms |
| Login | 0 | 78.734 | Totals: 41 passed, 0 failed, 5 skipped, 0 blacklisted, 77073ms |
| friends | 0 | 1.888 | Totals: 7 passed, 0 failed, 0 skipped, 0 blacklisted, 50ms |
| broadcast | 0 | 1.988 | Totals: 8 passed, 0 failed, 0 skipped, 0 blacklisted, 193ms |
| password-change | 2 | 32.725 | Totals: 2 passed, 2 failed, 0 skipped, 0 blacklisted, 31006ms |

UiZoom's five rows sample actual component edges/thickness and white inner surface across1→2→1, all #dedede. Local/remote menus and common dialog behaviors passed as listed. Actual synthetic video-shell-background edge was also #dedede. Music played only an owned silence WAV and stopped on close. Login used its existing mock/owned component path; all five live opt-in probes skipped, no production login or approval was performed.

PDF on macOS contains only the file-validation slot (3/0 including init/cleanup); the Windows-only in-app preview and loading-close slots were not compiled and are not claimed as Mac coverage.

## Retained native failures / pending foreground verification

The owned video log explicitly recorded `frontmost=com.apple.loginwindow`, `active=0`, `space=0`. PDF-password's active-application precondition saw ApplicationInactive; both password-change cases failed window.isActiveWindow. Main plus-menu closed, but returned-focus add->hasFocus failed. Video More readiness and volume popup visible-hit-target failed; the subsequent fullscreen surface geometry also differed. Keep each raw fail, totals and context separately. This run has no old-source comparison for these failures: the foreground precondition was not met, but that is not proof every failure is non-regression or solely caused by that condition.

No repeat was made to force these items green, and no activation/unlock workaround, TCC, product code or assertion was changed. The old standalone Cocoa ActionPopup outside-press full suite was not run. Once GUI interaction conditions recover, these exact affected slots remain pending; current run is not all-green native acceptance.

## Visual inspection and remaining boundaries

Personally inspected owned ActionPopup, confirm, input, file preview, enlarged QMenu, local reply menu, synthetic video-shell background and music captures. White/pale outer surfaces were visible. Several PNG carriers intentionally have transparent outer pixels, which this viewer displays as black; this is not a painted black popup outline. Input focus and black action-button fills were not treated as outer-frame defects. All selected proof images are owned Qt component/synthetic captures; no desktop screenshot or user content is sent.

Scope counts are declarations rather than rendered-window acceptance:27 existing marker roles added plus3 conversation-menu roles, with Task2 existing =32 potential painted declarations; carrier false and embedded CloudDrive remain excluded from popup painting. Other app marked panels have source-role/normal-compilation coverage, not every live state opened. Qt/system MessageBox/Input/OS titlebars/pickers remain separately audited platform boundaries, not counted as tested custom surfaces. Published501, source/tag and independent iOS candidates remain unchanged. No real Cloud/camera/permission/remote consent operation was invoked.

Raw logs and local artifacts: `/private/tmp/maichat-popup-border-790-20261201`. This report and sanitized Qt result excerpts retain failed and skipped items, not just passed cases.

## Root receipt verification

Root received149,174 bytes and independently verified ZIP SHA256 `63cbc3f6a99035b5c0493d2453b9b47772b7ed79bc605b316f7185c6c836ad37`, all45 internal sizes/hashes and the30 post-verification source hashes against7909fe99's committed Git blobs. All seven selected owned/synthetic images were inspected. Root checked the sanitized results against the stated pass/fail/skip totals, including the volume case's two failure events but one failed-case count. This documentation merge does not modify product source or promote the pending foreground-dependent cases to passing acceptance.
