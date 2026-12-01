# Desktop startup, Task surfaces and tool-summary spacing

## Request and reproduction

2026-12-01, Windows 11 x64, Qt 6.12.0 Release/MSVC 2022. Root is the sole Desktop product writer; Mac supplied screenshots and read-only call-chain findings. This work follows the published desktop 5.0.1 and does not replace its tag, assets or installed application.

The three reported operations and expected results are:

1. Complete desktop login while the current account's local conversation store opens slowly. The wait should explain the operation in an application card, remain responsive, and allow safe cancellation. Quick startup should not flash a dialog.
2. Open the message-associated Task list, then create/edit, calendar, advanced options and cancellation confirmation. Use the supplied thin pale border/soft shadow reference, retaining one live dialog and the draft.
3. View `shell 调用 3 次 · 已完成` and expand/collapse local and remote tool groups. The complete text and chevron must occupy separate space. Expanding must retain existing read/owner behavior.

Original screenshots did not establish Windows display scaling or the selected MaiChat font/text/UI scale. Mac asked the originating user; no answer was available during this verification. A 3840px screenshot alone is not evidence of these settings.

## Evidence and minimal changes

- Startup originally used a native `QProgressDialog`. Only presentation was replaced with a private modal painted card, local explanation, indeterminate activity bar, Cancel and close controls. Escape/close request the same cancellation token and keep feedback visible until the worker returns. The existing 200ms default delay, queued phases, opener/options, watcher/event loop, failure semantics and exact store handoff remain.
- Task's local `1px #dedede` rule was overridden by the appended generic `UiPalette::decorateStyle` border. An explicit `maichatPopupRole="message"` opt-in now selects the thin pale edge. Unmarked/generic popups retain the existing generated width/color. The Task painted frame owns the effect; its transparent carrier reserves the actual asymmetric Qt effect bounds. Layout/handlers and inline advanced/cancel frames remain in the same dialog. The calendar retains Qt's ordinary popup carrier and date/focus behavior.
- Tool summary geometry reproduced a text/chevron space conflict: the old button reserved 22 scaled pixels, while the child chevron occupied 28 plus a 2px margin. At the original test font the text rectangle ended at x144 and the chevron began at x137. Restoring a 34px reserve gives the child footprint plus a 4px gap without changing strings, status, classification or handlers.

The geometry conflict is proven. The default old capture had `erasedInk=0`; the exact glyph-obscuring mechanism in the user's original environment was not reproduced. This change must not be described as full reproduction or final acceptance of that original screenshot.

## Retained failures and calibration

Private evidence is under `.cache/desktop-local-ui-20261201/` (not committed).

- `baseline/`: original summary separation assertion failed before the spacing fix. `popup-red/`: message-role border assertion failed before the opt-in implementation; generic color assertion passed.
- The first screenshot-enabled storage test raced its old fixed 150ms synthetic opener. The same old product passed without capture. The owned fixture now holds the opener until five GUI ticks and visible progress, bounded by 3s; original old-component checks then passed together. Business assertions were retained.
- `bounds-red/`: the first card candidate's transparent carrier overlapped the Task entry. Native geometry assertion failed (2 pass, 1 fail). The final placement keeps the whole carrier below the entry and measures actual shadow bounds rather than estimating symmetric margins.
- Visual fixtures register packaged fonts through `tests/support/BundledUiFonts.h` before choosing family names. Earlier fallback-font captures remain evidence, not the final font-fidelity claim.
- The first multi-family matrix set a parent font, but the styled child retained the application font; its logs exposed that calibration error. `font-preferences-final/` now switches through the real `UiZoom::setFontFamilyId` preference and asserts the actual button font family. Earlier candidate1–3 multi-family row counts are not evidence of distinct font coverage.

## Verification and boundaries

Normal product targets use fake client OFF/local preview OFF. The owned build lane remains based at desktop source `5ec41b6481d7e797ca3506f02a9b73886bae058a`; `candidate3/source-inputs.json` records the normalized SHA256 of each exact Root source/test overlay, based on Root HEAD `27d613d9` before this implementation commit. Do not substitute the lane Git HEAD for the overlay's actual source identity.

Windows checks enter only through `MaiChat/desktop/scripts/run-tests-windows.ps1`:

- Storage: slow/quick open, GUI heartbeat, prepared-store identity, failure without empty-store fallback, cancellation/close/Escape and ready race, isolated persistent store and legacy preservation.
- Task: 14 pass, 0 fail, including the native carrier/entry nonintersection and complete effect bounds, owner shade, draft, calendar/advanced, Enter, cancellation confirmation and stale callbacks.
- UiZoom: 22 pass, 0 fail, including message-only border opt-in and unchanged generic border through zoom refresh.
- Summary: complete text/ink containment, text/chevron gap, click states and no child erasure across native `QT_SCALE_FACTOR` 1/1.25/1.5/2, standard/extraLarge text and UI zoom 0.8/1/2. Final actual families: Microsoft YaHei UI (system), Noto Sans SC, Noto Serif SC, Microsoft YaHei and SimSun. Each DPI run: 30 combinations plus init/cleanup, 32 pass, 0 fail. The logs prove different actual fonts and measured widths, and large Noto/SimSun captures were inspected.
- Real local transcript drivers: category ownership and retained session messages, 4 pass, 0 fail. Remote category driver: 15 pass, 0 fail. Synthetic owned records/transport only; no real tool execution, Auth, paid model call or scheduled task mutation.

Actual owned native captures were inspected: startup/preparing-cancel, Task list/editor with owner shade, advanced/cancel/draft, native calendar, and summary text/chevron. Native calendar chrome remains Qt's baseline. This is not an assertion of a new custom calendar or a real-account login/storage experience.

Normal `maichat` build/deploy passed (candidate3, 18.567s); PE gate resolved 116 imports for three binaries and Qt plugins. The private portable package passed the same dependency gate. Staging and the actual extracted ZIP both passed bare-PATH `--smoke`, with actual process path, PID and loaded-module verification. App SHA256: `f9d1bf05c38b7face9b3994db2a2ebc3e73104aecfb10fca924660e4d3bc8a33`. All extracted files matched staging. The first ZIP driver assumed an enclosing directory, stopped before ZIP launch, and was corrected to the package's existing flat layout; package bytes were unchanged. Proof: `package/smoke-stage.json`, `smoke-zip.json`, `zip-byte-equality.json`.

Mac normal consumer verification of exact commit `1864367dd27c28e351ff494d476eb4728087e834` subsequently passed: normal arm64 Release build 0/28.437s (minimum target14.4), Cocoa storage exit0, Task14/0, offscreen Zoom22/0, Cocoa local summary21/0 and remote15/0. Actual font families were system, Noto Sans SC and Noto Serif SC; Mac inspected startup/cancel, Task/shade and summary captures. Normal cache-App `--smoke` passed under an owned profile with network and user AppData denied; this was not a new distribution package or an accepted login. Root verified all ten receipt file hashes and the exact source binding. Proof ZIP SHA256: `facb3d3d3b656d83d668065874e7012b9b35c52fc7aacfeea6ac7c67fff1bec3`.

No user application was stopped or replaced. iOS QR/device installation and the wider message/composer visual work remain independent.
