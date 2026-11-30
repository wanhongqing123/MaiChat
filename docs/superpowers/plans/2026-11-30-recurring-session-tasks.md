# Recurring Session tasks implementation plan

**Goal:** Fixed-interval Agent tasks with a visible creation-center management UI,
using the existing owner-device store and executor.

**Architecture:** Extend the typed SQLite task/store/runner; adapt model tools and
ordinary bounded task-management requests to that same implementation. Controller
and native workers isolate storage from GUI threads. Remote commands retain the
existing authenticated owner envelope and wait for business receipts. A new v6
tool-catalog namespace makes optional recurrence schemas discoverable while
preserving old v5/mode-v1/summary-v1 bytes.

**Tech stack:** Existing C++17/SQLite/OpenSSL, Qt Widgets, Android native Views,
iOS SwiftUI/C ABI and SessionSync command transport. No new service or executor.

## Shared scheduling and schema

- [x] Preserve one-shot defaults, old rows, ownership/revisions/approvals and
  uncertain-startup semantics in MaiSessionSchedule.{h,cpp}/Tools.cpp.
- [x] Add optional60-second..366-day fixed intervals, atomic anchored advancement,
  no overlap/backlog, missed-window skipping and bounded expired-row processing.
- [x] Preserve submitted occurrence guards and latest receipt across busy defer.
- [x] Persist immutable original-create fingerprints for safe identical retries
  after recurrence advances or a later edit changes the current row.
- [x] Exercise deterministic store/tool/runner RED/GREEN in owned fixtures, then
  run the real normal mai_session_schedule target.
- [x] Add v6 through the existing catalog upgrade mechanism. Test v5 base/appends,
  summary/mode and prior history unchanged; new same-name tools expose recurrence.
  Run identical new tests with old v5 source for expected RED, then normal v6 GREEN.

## Ordinary API, owner routing and UI

- [x] Add shared MaiSessionTaskManagement adapter with strict identities and
 48KiB results. List summaries and byte-page complete instructions with revision,
  Base64 and explicit completion; never edit a truncated body.
- [x] Add Controller GUI-safe worker API and native C ABI operations. Serialize
  schedule lifecycle/management work, check deletion races and join before Agent
  destruction. Test destroyed contexts and bounded malformed failures.
- [x] Route five owner-bound task actions through existing Desktop/Android
  SessionSync paths; validate final owner/account/login/session/request/command
  receipts. Transport ACK is not task success. Fence stale retry attempts.
- [x] Add Desktop visible task button and ordinary list/create/edit/cancel dialog;
  wire local and remote owners, complete UTF-8 paging, no-op/partial edits, retained
  drafts and idempotent retries. Test long existing titles without truncation.
- [x] Add Android ordinary dialog/menu/lifecycle handling and deterministic tests.
- [x] Consume the exact shared backend on Mac/iOS, then add iOS ordinary model
  bridge, owner routing and management sheet/entry with equivalent safeguards.

## Verification and delivery

- [x] Normal Windows App/build and required eight relevant Core suites; normal
  scheduler, Controller, task dialog and remote detail tests.
- [x] Investigate full Host regression failures using explicit QTest output;
  correct only demonstrated fixture database selection and canceled-sampling
  assumptions, retaining assertions. Full Host now105pass/0fail/1expectedTLSskip.
- [x] Android normal Java/owned UI and owner-routing tests. Independent review
  findings receive meaningful RED/GREEN, not just source assertions.
- [x] Complete final Windows consumer/source/hash binding and private App smoke
  after final UI text/fixes. Retain original failures and all platform limits.
- [x] Record tests, runtime/app-alive constraints, no live tasks/provider calls,
  scope upgrade cost and unchanged installed/released builds in diagnostics.
- [x] Commit/push reviewed Windows/Android/backend checkpoint4c051ba2 and supply
  exact inputs for downstream consumers. Root remains the only committer/publisher.
- [x] Bind Mac native/iOS results to the final twelve canonical source inputs.
  Native C ABI, eight ordinary Swift unit cases and real owned Simulator entry,
  periodic CRUD/owner receipts and cancel regressions passed. Retain the original
  missing-entry/cancel REDs and driver preparation failures. Normal unsigned
  Simulator Release compiles/links; no real-device or installed-user acceptance.
