# Qt tool restore, persistence and prepared presentation I/O

## Final Windows native controls (Root)

The final frozen input set was built with the normal Release configuration.
`im-tool-final-native` ran eight existing tool/quote/hover slots on the Windows
platform plugin, including the four hover data cases: 13 pass / 0 fail / 0 skip.
Binary SHA256 was
`321ef0128f94d463806095a47af8f7270b4150cdab4ea3a5f8d3c6b4780d7d2e`.
Root viewed the actual owned PNGs under
`.cache/core-stream-failure-20261208/im-tool-final-native-ui/`, including the
collapsed group, ordinary-text/turn boundaries, the 29-to-36 quote expansion and
highlight, and the single card's original parameters/cwd/output. These controls
do not operate the system clipboard, real accounts, provider API, or customer App.

The optional row render slot was then run separately with its required capture
prefix on Windows: `im-tool-final-file-reference-render`, exit 0, same final row
binary SHA256 `247a41d457f1b7f82573d61c821bbd3a09522128a81231dbf84487e4f5176b68`.
Root viewed the full D path/line/file marker and its two-copy-action popup. It
closes without choosing an action. The prior full row result remains correctly
46 pass / 0 fail / 1 environment-gated skip; this separate run is not counted
back into it. No installed/running App was replaced, and the private 9ed1 bundle
does not contain Phase C.

Phase C starts after the independently verified A/B commit `9ed1ece5` on main
(parent `b546037a`). Windows source review found remaining owner SQL in
`restoreToolEvents` (`loadToolCards`, `loadToolFrames`), `ingestToolFrame`
(`persistToolFrame`) and `applyToolCard` (`upsertToolCard`). `MainWindow` also
decodes canonical card JSON, and the captured card widget formats large JSON on
the owner. A/B evidence remains in the separate startup/private I/O record.

The authorized design uses the existing single-thread persistence pool for the
one reducer's restore/reset/peer-clear/process and original SQL operations.
Checked bounded restore rows distinguish empty storage from failed SELECTs.
Each accepted job retains its original existing-file session; UI publication
checks captured account, connection/query/scope and peer epochs. Restore errors
retain disconnect/delete/reconnect behavior. No second reducer, worker pool,
wire format or SDK conversion is introduced.

A plain transient prepared card snapshot moves decoding and field formatting to
the same worker preparation path used by canonical cards and database history
decoding. Existing row/widgets consume it without a UI parse fallback. Captured
card field paging and existing Host/action leases remain intact. Synthetic tests
must explicitly call the same ordinary preparation helper.

Initial owned controls observe actual SQLite statements and opens, hold worker
restore/raw writes, and sample a 5 ms heartbeat for 60 ms. Live cases retain
commit-before-publication, duplicate unread ownership, clear ordering and
original-file durability with zero stale owner UI. Root alone runs builds,
tests, GUI/devices and Git; this worker does not claim real-account acceptance.

## Initial evidence and review

Root observed the original Phase C controls fail against A/B source `7959d813`:
2 pass / 4 fail in `im-tool-io-red-native.txt` (binary SHA256 prefix `2f65eafa`).
Restore performed 2 owner SELECTs instead of zero; each of the three live cases
performed 4 owner mutations instead of zero. The forwarding VFS and SQL probes
were retained, with their application-owned pools joined before observer teardown.

The first real implementation build compiled App/DB and found a fixture's old
`QJsonObject::isEmpty()` assertion after the display field became a shared
prepared value. It was changed to the equivalent null-pointer assertion; the
typed host field contract was not changed. Two source literals damaged by shell
encoding were restored with direct Unicode patches. A preliminary source-copy
build was separately marked invalid by Root and is not counted as verification.

Independent review also identified an ordering gap: canonical upsert commits
and removes transfer fragments before a later contact mutation can fail. The
new `toolContactFailureKeepsAReplayableVisibleCard` control rejects only the
owned peer contact INSERT, then removes the trigger and replays the same valid
frame, requiring recovery of one visible card without duplicate unread growth.
Root runs the actual failure control before the ordering change.

Root's normal application plus seven targets compiled with exit code 0 and PE
check `3/1160`. The first worker controls passed 6 / 0, retaining held SQL,
owner SQL zero and live/clear/account boundaries. The shared row suite passed
46 / 0 with one environment-dependent native-render skip, recorded separately
from prior real native coverage.

Root then observed the contact recovery RED in
`im-tool-contact-red-native.txt` (binary SHA256 prefix `726f1b9a`): 2 pass /
1 fail, replay left the peer card count at zero instead of one after the error,
zero initial UI and trigger removal checks had passed. Contact confirmation now
precedes the original canonical-card transaction, so refusal leaves committed
raw fragments available for restore/replay. The canonical upsert/fragment-removal
SQL transaction itself is unchanged; no error is swallowed.

The first full App run had 74 pass / 3 fail: contact recovery plus two old tool
fixtures observing asynchronous work before completion. After those completion
waits were corrected without relaxing their contracts, Root reproduced the
destructive mixed-batch control as 3 / 1 in
`im-tool-destructive-red-native.txt`: errors 2, destroyed App and incoming 0
passed, but `stateChanged` was 2 instead of 0. Tool batch tails now continue only
after the GUI-side result/error callback and captured lifetime/account/query/
connection checks. Ordinary row publication retains its real state-change
notification; queue admission alone no longer refreshes a rejected old batch.
Root separately confirmed contact recovery GREEN as 3 / 0.

The initial eight-slot MainWindow run had 12 pass / 1 fail: the stable-history
quote case saw 30 tool cards instead of 29. Its owned tool-frame and Fake ACK
timestamps use full milliseconds while pending sends retain the established
second-aligned contract (`ChatStateTest` requires `% 1000 == 0`). The fixture now
waits for that quote's actual durable `Sent` receipt before constructing its
stable-history window; all original 29-card/36-member/quote/anchor checks remain.
This is not a pending-send visibility fix. Real SDK receive ordering adds an
ordinal within a second, while SDK ACKs carry whole seconds; possible same-second
pending ordering remains a separate issue requiring independent reproduction.
No ChatState or SDK time contract was changed in this phase.

The quote setup then passed its original 29-card assertion. A following stale
fixture property expected `quoteMsgId`, although the existing neutral row contract
already exposes `quoteTargetId`; only the fixture's property lookup was corrected,
retaining target identity, click, expansion, highlight and anchor assertions.

Root's continuation rerun passed contact/merge behavior but retained one
destructive-phase state signal. The owned probe showed startup metadata changing
false-to-true during first failure and a connected refresh true-to-true during the
destructive phase, both with zero peer rows. The fixture now awaits real public
connection readiness and completes both application-owned startup snapshots
before installing the failure trigger; its measured failure-period `changed == 0`
assertion is unchanged.

Independent review also extended the held batch to distinct tool calls for the
same cleared peer and another peer. Root reproduced durable same-peer rows 1
instead of 0 after confirming the different peer row was 1. The original batch
now retains one immutable per-peer admission epoch map through every async tail.
Cleared peers are skipped individually; different peers and a new post-clear SDK
batch keep their own admission. No whole-tail discard or second worker was added.

Root ran three owned slots on native Windows, not offscreen: 5 pass / 0 fail,
binary SHA256 prefix `83d3a0f3`, captures under `im-tool-native-ui/`. Root reviewed
three PNGs. The quote's original 29-to-36 materialization, actual click/highlight/
anchor, single-card three-field layout, and incremental expanded-row identity
checks passed. That run used App `2dd0a3` and the unchanged prepared-presentation
components; it is recorded separately from final `2aa228` batch-epoch verification
and is not presented as full real-account application acceptance.

The ordinary test card builder now explicitly prepares the same transient
snapshot, including legacy/incomplete-identity display cards. Fixtures that
subsequently mutate raw card JSON re-prepare it after the final mutation. The
legacy UI control additionally requires output `42`, retaining its two visible
standalone cards and original non-grouping/identity checks; an empty unprepared
card can no longer satisfy that control. No UI parse fallback was introduced.

## Final frozen-source verification

Root's final nine-target build completed with exit code 0 and PE check
`3/1160`. Results under `.cache/core-stream-failure-20261208/im-tool-final-*`
on Windows, 2026-12-09:

| Suite | Result |
| --- | --- |
| Application, including worker/failure/epoch controls | 78 pass / 0 fail |
| Host tools | 29 / 0 |
| Local database | 41 / 0 |
| ChatState, preserving the second-aligned send contract | 20 / 0 |
| Group history | 16 / 0 |
| Owned group UI | 5 / 0 |
| Shared row | 46 / 0 / 1 environment-dependent native-render skip |

Root keeps the native Windows tool-slot rerun and the skipped row's dedicated
native run separate; their final receipts are added after execution, not borrowed
from A/B or the earlier `2dd0a3` component run. The original held-clear,
destructive-error and contact-retry controls also passed together as 5 / 0 in
`im-tool-peer-epoch-green-native.txt`, after their independently recorded REDs.

The final 18-file input ledger is `im-tool-final-inputs.json`. Principal product
hashes are App implementation
`2aa228e1d8a988db4bf0d63b23ad023f8f95a287f452fbfed5537be981dde0f9`,
App header `4491365bb4548fc87e03a8fb3ab6406e9197bf0d8eee1022150661388dca64c2`,
DB implementation `dcdd5af28f3647fce2d44db9c5d4ec789956f3bdd47bbec0ee54a439d9b064a1`,
DB header `623de2891c02e95503c40be544b8200ab4930ffc0b400c61f57758b5209ac5ec`
and prepared snapshot helper
`24d8499198cb4d392171093d4e720f4d4535341aa26c432727bb0098fab7f51a`.

Read-only call-chain audit of this App snapshot found five remaining facade
calls: scope getters at lines 372/1612, cached path getters at 493/533, and a
scope-value setter at 1720. They copy/compare QString values; the cached path
getter performs no stat or SQLite file-control operation. Reader creation at
447/813/1441/1692 belongs to `messageQueryPool_`; write-session creation at
1121 belongs to the single `messagePersistencePool_`. Tool restore/raw/card/
contact SQL reaches that same lane through `queueToolWork` and `queuePersistence`.
No owner-thread SQL method remains in this audited App path. This does not claim
that the whole process performs no owner-thread filesystem activity.

All executions and visual reviews are Root's centralized runs. The worker did
not build, run GUI/IM, change the running application/public endpoint, or mutate
Git. ChatState product and SDK timestamp semantics remain unchanged; the pending
same-second ordering issue above is not fixed or declared risk-free here.
