# Local-only normal IM history implementation plan

> **For agentic workers:** execute each platform's RED → minimal change → GREEN
> sequence independently; Root owns all builds, device actions, Git and integration.

**Goal:** Normal IM first entry, re-entry, scrolling, host reads and reconnect do
not request SDK message history. Existing application storage is authoritative.

**Architecture:** Remove active C2C/group SDK pulls and their dedicated remote
pagination state. Reuse the existing SQLite readers, workers, keysets, owner/clear
epochs and UI anchor restoration. Preserve live/offline delivery, durable incoming
and outgoing ACKs, metadata refresh, explicit deletion and Creator source protocols.

**Tech stack:** existing Qt/C++ desktop, Java Android, owned SDK brokers and local
SQLite fixtures. Work directly on main; preserve unrelated Skill/Qt work.

The user has explicitly selected this design. Keeping SDK cache/cloud fallback
would retain a second history path; adding a new history engine or repair UI is
outside the approved scope. No extra permission round is needed for code/tests.

## Qt

- [x] First add owned broker controls: a logged-in conversation list must not
  initiate getMessageList; local group rows must open/reopen/page and complete
  host history while SDK history is held, with SDK history request count zero.
- [x] Root builds and runs the old product with these controls; retain real RED.
- [x] Remove TimSdkRemoteIMClient's RecentHistoryPull/continuation initiated by
  conversation-list refresh. Do not delete directory/profile metadata handlers
  or common real-time decoders.
- [x] Make group first/earlier/ensure/host readiness use the existing local
  history worker and keyset only; remove remote cursor/loaded/in-flight state.
  Keep group sequence metadata used for real-time ordering, dedupe and ACK.
- [x] Root runs the same controls and existing App/DB/group/host/trigger/UI
  regressions, native owned title/anchor checks and the normal Release build.

Files: desktop app/RemoteIMApplication, im/TimSdkRemoteIMClient and only necessary
SDK adapter interface cleanup; existing tests and diagnostics. No Core changes,
no Creator renderer rewrite, and no iOS changes.

## Android

- [x] First add production-route owned broker controls with real local group
  rows: first/re-entry/older/host reads complete with SDK held and history count
  zero; preserve local keyset/clear/account and original viewport assertions.
- [x] Root builds/runs baseline RED before production edits.
- [x] Replace the online group-history branch with the existing local group page
  worker for initial and earlier reads; finish waiters from the local receipt.
  Remove dedicated SDK history cursors and callers from group directory refresh.
- [x] Preserve private loadConversationPage and the local restoreToolHistory;
  preserve all live receive/write/ACK and media source paths. Remove only unused
  SDK history adapter code after checking all real callers.
- [x] Root runs relevant JVM and owned isolated native group/local-read/anchor
  controls, without reading normal account/chat/clipboard. Product and test APK
  identities are frozen separately; normal App is not replaced during RED/GREEN.

Files: Android RemoteIMSessionController/TencentIMClient plus strictly necessary
local store/host call adaptations, existing tests and diagnostics. No new engine,
JNI/shared parser or normal-keyboard policy change.

## Integration

- [x] Independent source review of removed paths and retained live/data authority.
- [x] Record first failures, source/input hashes, actual result counts and native
  evidence without borrowing iOS results or claiming real network counts.
- [x] Separate main commits and normal artifacts per platform; deployment or user
  process replacement remains a concrete final step with its existing boundaries.

Execution receipts: Qt fd6b17fc, Android b6ac5eac; normal Android302 installed/PID18879. Windows fd6 private ZIP passed both smoke runs but has not replaced the user process. Details and first failures are in the platform diagnostics; iOS remains separately owned.
