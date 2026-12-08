# Android typed reconnection progress

2026-12-08, PKD130 / Android15. The existing shared C++ bridge supplies nullable
`modelRetry={sessionId,turnId,attempt,limit,delayMs,waitingForConnection}`.
Previously Android never projected it, so a busy Creator row kept its ordinary
thinking text even while Core retried. Reproduce through an owned active remote
snapshot; expect finite2/5 or a connection wait in that same status line, with
draft/Send/Stop available. UI must not schedule model requests or rebuild bodies.

Controller prepares an immutable typed value on its existing worker, validates
all six fields and the selected busy turn, and rejects stale account/owner/turn
receipts. changed=false retains progress; accepted null/terminal/clear/switch
removes it. Remote progress shares the existing live-metadata gate. Retry does
not enter message fingerprints or stored/model text. Panel updates only mounted
status metadata; steering selects the latest active root's last fragment.

The original13 JVM methods produced11 failures (missing progress/live merge) and
two passing negative controls. The first candidate passed12; the remaining test
used an empty message increment as Clear. It was corrected to the actual clear
action with an owned native success receipt, preserving the empty-list assertion
and adding clear-count/reset-generation checks. Product code was unchanged by
that correction. Final13 plus prior49 methods passed62/0/0.

`ModelRetryInstrumentedTest` initializes the real native controller and mounted
Panel, then uses the ordinary owned read-only remote snapshot seam. Finite,
unbounded wait, unchanged and null phases retain the exact row/status/list
bounds, message-list identity and fingerprint. Actual report values are
adapterNotifications0, mainDiskViolations0, one initial history read, one existing
read-only configuration receipt, mutableCommands0; draft/input/Stop remain enabled.
Root viewed actual finite and wait PNGs. This proves UI consumption, not real
provider reconnection. Core transport tests are separate owned loopback evidence.

The300 isolated app SHA is
`404475b6e09a00a2ba40f3d84022c55614ba114c3b7862379f65eb6d76415d16`,
test APK `9b4b56f92f811c21f039cba57f60b4aba1be5f0dd2ff86836e9723708cd06b60`.
The complete ten-method native runner passed after360.618 s; its outer360 s
driver timed out and remains failed. A separate completion receipt verifies the
full runner terminal and41 owned evidence files. Normal299 APK remained
`a157829594fef104c8f5e367cefb1edf01dc8cbd3081c7cfa0fc9be32aac1edf`.
No normal account/chat or system clipboard was read or cleared. Normal300
preserved-data update is a separate following step.

Per-message Creator quote/elapsed controls and a shared IM/Creator row renderer
are still a separate migration with four recorded RED tests; this change does
not claim that styling requirement is finished.
