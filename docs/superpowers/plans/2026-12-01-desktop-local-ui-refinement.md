# Desktop local UI refinement implementation plan

> **For agentic workers:** Use superpowers:executing-plans task-by-task. Root is the sole product writer; read-only parallel investigations are complete.

**Goal:** Improve the reported startup waiting card, soften conversation Task popup surfaces and fix clipped tool summaries without changing their behavior.

**Architecture:** Keep storage and Task state machines intact. Use local painted-card presentation and explicit popup styling opt-ins; retain generic popup defaults. Prove summary text/chevron separation using actual Qt geometry and native captures.

**Tech Stack:** C++17, Qt6 Widgets/Concurrent, existing UiZoom/UiPalette, normal Release cache and official Windows wrapper.

## Startup presentation

Files: DesktopAgentStoragePreparation.cpp and AgentStoragePreparationTest.cpp. Do not modify MaiAgent.

- [x] Build/run the existing `agent_storage_preparation_test` and capture the actual old wait UI with `MAICHAT_STORAGE_PREPARATION_CAPTURE` under an owned profile.
- [x] Keep `delay.start(qMax(0, progressDelayMs))`, the opener/options, watcher/event-loop lifetime, error mapping and result transfer unchanged. Replace only the progress presentation with a private application-modal card, safe reject/close-to-cancel and a thin `QProgressBar` range0..0.
- [x] Keep all original storage/cancel/error/ownership assertions. Adapt the visibility helper to the stable `agentStoragePreparation` object name rather than the old QProgressDialog type, then rerun the same cases and inspect normal/preparing-cancel captures.

## Task surfaces

Files: UiPalette.h, AgentSessionTaskDialog.cpp/header, UiZoomTest.cpp and AgentSessionTaskDialogTest.cpp.

- [x] Capture old Task list/editor via existing owned tests; retain raw source/styling evidence that the generic decorator overrides the local rule.
- [x] Add `maichatPopupRole="message"` handling only inside the existing marked-surface decorator. Generic `maichatPopupSurface` behavior without the role stays unchanged. Mark the Task painted inner frame before styling; preserve one live page stack and existing runtime/handlers.
- [x] Use transparent outer margins and the existing soft-shadow precedent. Scope calendar styling to this Task date editor; keep advanced/cancel frames inline.
- [x] Verify a generic marked surface still uses the configured border while a message surface remains subtle after zoom refresh. Run original Task cases covering cancel, calendar/advanced draft, ownership and outside dismissal; inspect actual native captures.

## Summary clipping

Files: AgentToolGroupWidget.cpp and existing local/remote summary tests.

- [x] Extend the existing arrow/click case with the reported complete title and actual Qt text contents/ink versus chevron geometry. Run before the fix; retain RED and capture.
- [x] First test the minimal reserve correction34 instead of22, preserving AlignLeft/title/handlers. Update only geometry demonstrated wrong by the font/zoom matrix.
- [x] Run the same local case and RemoteToolDetailTest groupSummaryCategories; inspect collapsed/expanded original titles at native DPI/font settings and ensure click/read behavior is unchanged.

## Delivery

- [x] Run the normal App target and focused storage, Task, summary and zoom checks through `MaiChat/desktop/scripts/run-tests-windows.ps1`; review captures, not just exit codes.
- [x] Commit only owned source/tests/diagnostics on main, preserving initial Qt/untracked work. Provide a frozen narrow delta for Mac normal consumer verification. No automatic new release, old asset replacement, real model/task/login operation or installed-App stop.
