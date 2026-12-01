# Desktop local UI refinement

The user supplied an actual startup progress dialog, Task popup screenshots and a clipped tool-summary row, plus explicit Codex references for pale thin borders and soft shadows. Root owns the three product changes; Mac and local reviewers remain read-only until a source freeze. This is independent work after the published5.0.1/tag5ec, which remains unchanged.

## Reproduction and accepted direction

1. After desktop login succeeds, a slow local-store open (>the existing200ms delay) displays an unstyled QProgressDialog before MainWindow exists. Replace its presentation with the already accepted white rounded-card language: clear startup title, plain explanation of local conversation preparation, a thin indeterminate activity indicator and a visible cancel action. Quick opens still show nothing. Use a transparent carrier and inner painted surface for an unclipped soft shadow. Keep keyboard/window-close cancellation safe and visible until the worker stops.
2. Open a conversation's Task list, then create/edit, calendar, advanced section and cancellation confirmation. Match the supplied thin pale-gray edge/soft-shadow references. Opt in only message-owned surfaces; unrelated dialogs/navigation/settings/contacts/profiles/Cloud and global tint retain their accepted baseline. The Task list/editor already share one live dialog; preserve that state and its draft. Advanced/cancel frames remain inline. Calendar remains Qt's normal date popup. Weekly/Thursday text in the reference is not a request for new recurrence semantics.
3. Inspect shell/built-in/mixed tool summaries, collapsed and expanded, in local and remote conversation views. Entire summary text must remain visible and separated from the chevron at supported fonts, DPI and text/zoom settings. Preserve original title/status/classification and expand/read handlers. First reproduce actual layout/ink overlap, then apply the smallest correction; do not infer the rendering cause solely from source constants.

## Architecture and alternatives

Keep startup preparation's existing worker,200ms show delay, queued phase callbacks, cancellation token, result/error semantics and exact prepared-store handoff. A local private dialog presentation is preferable to merely repainting the native window, which retains its mismatched chrome. A new full startup page would change the flow unnecessarily. This is presentation work, not a storage migration change.

Task's current1px local stylesheet is overridden by UiPalette's appended generic popup rule. Use an explicit message-surface opt-in for the pale1px edge while preserving the generic generated border default. Add shadow margins around a painted inner frame rather than attaching a clipped effect to a top-level rectangle. Mark only actual message-owned surfaces, not every popup through global selectors or ancestry guesses.

The summary currently paints button text and lays out a separate child chevron. Source reserves22 scaled pixels while the child footprint is28+2; recent history changed the reserve34→22 while shrinking to content. Compare actual text contents/ink bounds and child geometry under the failing title. Restore sufficient measured reserve if that closes the reproduced overlap; avoid a wider widget redesign unless evidence requires it.

## Invariants and verification

- No Core/API/schema/permission/model/network change, real user database read or real task execution.
- Startup: GUI ticks continue; slow open visible; quick open does not flash; errors never become empty-store success; cancel/close propagates to the worker; cancellation at ready prevents startup; pending feedback stays visible; exact store ownership is transferred once. Existing business assertions remain.
- Task: anchored list toggle/outside dismissal, centered editor ownership shade, calendar/advanced draft retention, Enter/cancel behavior, first fetch and stale owner/session callback guards remain.
- Summary: original text and categories, chevron states/click target and expand-without-read behavior remain. Compare native Windows captures at100/125/150/200% DPI and available system/Chinese fonts; include text presets and a retained zoom round trip where applicable.
- Use owned normal targets and the official Windows test wrapper. Inspect actual before/after captures and run focused storage/Task/summary/zoom regressions. Run normal App deployment/PE checks before owned App startup. No change to published assets or user installations is implied.

The reference direction and previous app-popup language supply the visual decision; no new feature choice or unrelated redesign is introduced. Storage/backend and Task behavior remain the acceptance boundary for the presentation changes.
