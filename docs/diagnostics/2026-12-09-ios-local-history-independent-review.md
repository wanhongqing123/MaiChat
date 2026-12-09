# iOS local history and progress: independent source review

Reviewed on Windows, 2026-12-09, against `9acec5191d9666f4bd365a2b4b5f92e3b1d9614b`
and its merge `d4976a88a6`. The iOS product trees match. This is a read-only source
review; Windows did not build, run, install or inspect the user's iOS app.

The user's requirement is that ordinary IM reads persisted local messages, without
active SDK history backfill. AppState no longer calls SDK `toolHistory` or
`groupHistory` on first entry, re-entry, earlier pages, reconnect, directory refresh
or host reads. Dedicated remote cursors and scan state are removed. Local SQLite
page/account/clear controls remain, as do realtime receipt, tool-frame persistence,
durable ACK, outgoing delivery, metadata/membership refresh, explicit deletion,
authorized media retrieval and Creator's cross-device source protocol.

Accepted Creator requests alone hide the outgoing status footer. Unknown and failed
requests retain their confirmation/retry UI; ordinary IM status is unaffected.
Typed model retry is already selected-session/current-turn scoped before rendering.
Only the active busy activity fragment is hidden during retry, including a later
assistant segment whose ID differs from its original turn ID. Opacity preserves
layout; accessibility and hit testing are disabled for that hidden fragment.

No newly introduced confirmed P1/P2 was found in this difference. This is not a
claim that every pre-existing history/UI issue is resolved or that native tests ran
on Windows. Mac's five new native controls, two persisted tool/reopen controls,
one segment/turn control and two status screenshots remain its own receipts.

An existing group re-entry gap was identified in both the parent and reviewed source:
after forty messages are fully read, reopening resets the visible limit to twenty,
while the database reports no earlier rows. The remaining cached twenty can become
inaccessible. The original Swift author was notified before closure, with a required
cache-before-SQL control using the same forty messages and zero SDK reads. The author
reports this is being fixed in the separate 255 source; no uncommitted Swift result
is included in this review and Windows did not edit those files.

The latest peer receipt separately reports 4.0.4/254 installed without deleting data,
then launched without arguments; new bundle and PID30212 matched on two reads.
The packaging-time manifest's `installed=false` is historical, not rewritten.
The new first-gesture/reader-anchor changes belong to uncommitted 255 and are not
covered by 254's installation. Actual Mac App replacement and paused remote
discovery remain outside this review's actions.

## Two-gesture follow-up, 19266

Read-only follow-up against `19266a2cb847f003a5903ec54af2524187de0009` and
`8f82a0e6b9`: the iOS trees match. No newly confirmed P1/P2 was found.

The common UIKit reader uses registered real row rectangles and a stable source
key to preserve the original viewport pixel, rather than treating every content
height change as a prepend. Account/room/activation scope changes clear held
state; Creator includes selection/submission/page generation. Attachment tokens
prevent an old dismantle callback from detaching a newer binding. A prepared page
is released only to a subsequent independent gesture, which cannot immediately
request another page. Explicit return-to-latest, send-bottom positioning and
search navigation cancel the pending hold and retain their existing generations.

The earlier forty-cached/twenty-visible group re-entry gap is fixed by checking
the cached window before asking SQLite; no SDK fallback returns. Slow pages remain
held until readiness, which is an intentional boundary, not a newly reproduced
failure. Pending/late results and scope cancellation were checked in source.

Mac's actual SQLite/finger-held/late completion/next gesture <=1pt controls,
group re-entry and original append/latest/page set (5/0), plus Creator's separate
1/0, remain its receipts. The old hidden-sidebar selector failure is retained in
its diagnostic. Windows did not run UIKit or inspect the user's phone.
At review time 255 was still building; 254/PID30212 remains the last received
installed identity. No result or installation status is borrowed across versions.

## Subsequent user failure: private-history browsing remains open

The later Mac receipt confirmed normal 255 installed and running at PID30275 on
two reads, with no data deletion. That installation fact remains valid. However,
the user then reported that ordinary private IM still cannot browse old messages.
This actual ChatView scenario is therefore **not fixed or accepted**. Previous
standalone reader/page-count controls and this source review do not override the
user's actual result. Original receipts are preserved rather than rewritten.

The Swift owner is taking RED through actual ChatView + AppState + SQLite, requiring
the second independent gesture to expose a known older row, not just a loaded
count of forty. Windows has not edited Swift or run UIKit. Read-only follow-up
identified two hypotheses for that owner's native controls: changed head with
unchanged collapsed-tool-group marker contentY may never mark a hold ready; a
released hold may encounter the near-top prelock again. Neither is represented
as the proved cause of the user's scene. Required observation is head/held head,
loading/readiness, stable anchor key and contentY delta across both gestures.

Mac fd6 build is also not passed: configure/generate encountered a missing imported
embedded-fftools include after old caches were found absent. No previous build or
package receipt is substituted for this new build, and the user's Mac App is unchanged.
