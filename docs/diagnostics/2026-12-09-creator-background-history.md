# Creator background history and automatic older pages

2026-12-08..09, Windows11 / MSVC14.44 / Qt6.12. Reproduce by switching among
large local and remote Creator sessions, scrolling toward older messages,
switching/clearing while a read is held, and receiving background metadata.
Expected: first six owners appear promptly, remaining fetched owners arrive in
bounded GUI turns, older pages load from upward intent without a manual button,
and source/pixel anchors survive. GUI code must not synchronously read storage.

Controller owns one serial read/mutation worker with backend lifetime. Local
history, controls and metadata prepare independent owned snapshots there. The
Panel applies snapshots after page/session/storage-owner and dependency-revision
checks; unrelated session activity does not starve the current page. Accepted
mutations are separate from cancellable reads and drain before worker shutdown.
Later accepted input prevents an old clear from erasing the new state. This is
not a new cross-process compare-and-swap guarantee.

Local and remote panels consume the same ConversationHistoryTrigger. Modified
and horizontal wheels, held/downward/unmoved thumbs do not request older pages.
Direction/threshold/action policy is not duplicated in the hosts. Hosts retain
their source cancellation and anchor/scroll generation checks. Remote pages use
ordinary returned owner/generation data, not fabricated transport identities.

## Reproduced handoff failures

Two independent deterministic failures were retained before their fixes:

1. A real metadata read held over the30ms deferred-fill opportunity left34
   fetched owners pending forever. Releasing the read did not publish the page.
   `pending-fill-red` produced2 pass/1 fail. A same-owner read completion now
   schedules the already fetched pending owners, preserving the existing timer
   deduplication. No extra database page is requested by this wake-up.
2. With40 owners ready, a real upward wheel during another metadata read was
   rejected by the generic read-busy gate. After release there was no older
   request or completion: `metadata-up-red` produced2 pass/1 fail. Older-page
   qualification now has its own accepted-request single-flight/epoch and waits
   in the existing serial queue. Owner reset and downward intent revoke it;
   an expired dispatcher never opens storage. Thresholds/cursor/revision checks
   remain authoritative. The same positive and two cancellation controls pass.

The original legacy fixture also needed two asynchronous preconditions, with
its assertions retained: an offscreen footer must be scrolled into the viewport
before checking visibility (its identity had never changed); the second80-row
page's queued completion must be observed before clearing the spy for a separate
empty-page probe. The exhausted-history count still must remain exactly1.
All earlier failure receipts remain; no product signal is suppressed for tests.

## Actual final checks

Release OFF/OFF normal maichat and affected targets compiled/linked0; deployed
runtime gate checked3 binaries/116 PE imports and Qt plugins. Root ran the
registered Windows wrapper with owned profiles and no real model request:

| Scope | Actual Qt result |
| --- | ---: |
| Controlled metadata/up/cancellation group | 5/0/0 |
| Creator automatic history | 23/0/0 |
| Legacy history | 17/0/0 |
| Controller owner reads | 4/0/0 |
| Remote automatic history | 8/0/0 |
| Typed retry UI | 8/0/0 |
| Ordinary IM application | 56/0/0 |
| Local message database | 40/0/0 |
| Host tools | 29/0/0 |
| MainWindow selected history/peer-switch paths | 6/0/0 |
| Directory/file references | 26/0/0 |
| Shared message component controls | 24/0/0 |

Full identities/logs are in `.cache/core-stream-failure-20261208/` under
`metadata-up-green`, `metadata-up-creator-full`, `final-pass-*`, and
`.cache/windows-post506-20261208/final-pass-qt-counts.json`.
Independent production review found no blocker in queue cancellation, revisions
or accepted-write lifetime. It did find that the working CMake overlay had lost
the existing retry-test registration; a task-only deferred registration had
masked that clean-configuration gap. The original formal block was restored.
With `CMAKE_PROJECT_MaiChatDesktop_INCLUDE` explicitly empty, reconfigure/build
exited0 and the CTest backtrace points only to the repository CMakeLists.
The formally registered retry suite then passed8/0 again, executable SHA-256
`fbc7e137ae2654527a45c17c7abf342548d8b3243890739b5ec3565f4a804d25`.
Its separate receipts are `formal-registration-*`; the earlier actual8/0 result
is retained as task-registration evidence, not proof of a clean registration.
The consumer checkout still records base b356f793 plus frozen per-file task
overlays in `metadata-up-green-build.json`; do not mislabel it a clean final
package. A final source-pinned package/runtime readback is a separate step.

Windows initially produced ordinary-IM54/1 because the owned VFS probe compared
forward-slash canonical paths with SQLite's backslash path. The owner kept the
original UI0/worker>0 assertions, normalized full owned paths, and recorded the
actual worker xOpen match. Final56/0 includes that probe; the earlier failure
is preserved. This was a test observation fix, not moving product IO to satisfy
a counter. See the separate owned-history-vfs diagnostic.

Shared row styling is not complete: the separate concrete-class/footer stage0
test currently reports4 pass/3 fail and remains outside this change. PC group
history is also a separately identified remaining path owned by the ordinary
IM host. No macOS GUI or customer installed-build acceptance is claimed here.
The frozen a985 Mac hotfix, running user Mac App and public5.0.6 assets are
unchanged. Existing paused Skill and Qt/user worktree content were preserved.
