# Qt ordinary IM startup and private persistence I/O

## Reproduction and expected behavior

On Windows, sign in with an existing IM history database, enter the ordinary
conversation list, receive an ordinary private message, send a reply, then clear
the conversation while an accepted write is pending. Startup and receipt work
must keep the Qt owner responsive. Clear must remain empty after pending writes
finish. Duplicate delivery must not add unread or duplicate notification events.

Read-only source inspection at baseline `7eb0bb34` found owner-thread startup
open/migration in `main.cpp`, metadata SELECTs in the application constructor and
connected callback, and direct private mutations in ingress, contacts, send ACK
and clear paths. `MainWindow` already renders the application caches. This is
source evidence, not a claim of reproduced real-device timing.

## Implementation phases and boundaries

1. Prepare the original IM database on the existing startup preparation worker
   before handing it to the owner. Read startup metadata through an independent
   read-only reader on the existing query pool. Publish immutable DTOs only after
   checking startup/account and per-peer epochs; connected refresh uses the same
   path. Cache the attached file name for UI identity comparisons; worker opens
   still reject moved/replaced attached files.
2. Reuse the existing single-thread message persistence pool and independent
   existing-file write sessions for ordinary private mutations. Capture the
   source lease at acceptance. Pending metadata receipts retain early readiness;
   ready/insert ownership is published only after commit. Batch sequence fences
   follow ordered write barriers. Clear and deletion join the same queue.

No new persistence engine or dependency is introduced. The original attached
handle is never used for worker transactions. Background sessions do not create
or migrate databases. Dedicated tool reducer restore/card/frame SQL remains a
separate, explicitly unconverted boundary in this change.

The implementation now shares the existing serialized queue for private and
group jobs. Startup snapshots wait behind accepted mutations, filter previews by
history epochs, and distinguish contact deletion from message clear. Automatic
snapshot retries retain the requested account generation. Private send ID/time/
status publication follows successful receipts, and machine-send completion
waits behind a storage-failure barrier before returning a stable remote ID.

## Owned validation

Root observed the two new fixtures fail against the unchanged product baseline:
`startupMetadataUsesWorkerSqlAndKeepsTheOwnerResponsive` reported owner reads 5
instead of 0; `privateIngressWaitsForDurabilityAndClearKeepsTheStoreEmpty`
reported owner writes 5 instead of 0. Each native run had 2 pass / 1 fail / 0
skip. Raw evidence remains in
`.cache/core-stream-failure-20261208/observed-startup-sql-red-native.txt` and
`observed-private-durable-red-native.txt`; these are Root's runs, not this
worker's execution.

Root's subsequent review RED run (`im-io-review-red-native.txt`, binary SHA256
prefix `fd33ffac`) observed 4 pass / 5 fail: announcement-observer clear left one
durable row instead of zero, and rejected first/adopt/time/status worker-session
opens each incorrectly reported machine-send success. Successful-open and
barrier-open controls passed. The same frozen controls are retained for GREEN.

The review changes retain the raw announcement's peer epoch through later
ready/visible delivery, retire admission canceled by a reentrant clear before
accepting its INSERT, and accumulate the entire persistence job result before
the next job starts, including session-open failure. Owner completion also
records that failure before emitting errors or invoking completion callbacks.

The original review controls subsequently passed in Root's GREEN run. The
combined A/B focus had 15 pass / 1 fail: the account-change fence stayed pending
because the fence source checked the SDK owner, raw/connection generations and
file, while the accepted write callback correctly rejected a changed profile
query generation. The source now captures and strictly checks that generation
(including rejecting uninitialized zero); provider replacement drains old
fences promptly. Original-file persistence jobs and stale UI publication checks
are unchanged.

Root's first full application run hit a worker access violation in the history
preparation fixture. Its forwarding VFS was stack-owned after the application,
but teardown waited only for the query pool; a new startup/clear persistence
session could still borrow that VFS until the later application destructor.
All forwarding-VFS fixture guards now wait for every application-owned pool
before destroying the observer. SQL/open/heartbeat/clear assertions are retained;
this changes only test-driver teardown, with no production GUI join added.

With the lifetime and profile-fence fixes, Root's full application run completed
without a crash: 71 pass / 1 fail. The remaining restart fixture still asserted
the restored group list immediately after construction, before the new metadata
snapshot completed. It now awaits `localMetadataReady()` before retaining the
original group count, history count and private/group separation assertions.
All new focused controls, including account fencing, passed in that run; the
group suite retained 16 pass / 0 fail.

Root's first Host suite had 19 pass / 10 fail. Five fixtures began measurement
before deferred startup preparation: legacy incoming setup rows were visible
before their queued writes committed, the preview was still pending, and the
startup snapshot's profile reads overlapped the query-only provider counters.
Those fixtures now await real startup readiness before reading setup records,
blocking the global pool, or installing measured profile providers. The startup
snapshot's shared persistence barrier follows all setup writes in these cases.
All original results, two-read cancellation, zero-read blocked-queue and
responsiveness assertions remain unchanged. No product behavior was changed for
these fixture preparation boundaries.

## A/B verification receipt (Windows, 2026-12-09)

Root reran the original controls and complete suites after the changes above:

| Evidence prefix under `.cache/core-stream-failure-20261208/` | Result |
| --- | --- |
| `im-io-full-final` | Application: 72 pass / 0 fail |
| `im-io-host-final` | Host tools: 29 pass / 0 fail |
| `im-io-group-fixed` | Group history: 16 pass / 0 fail |
| `im-io-db` | Local database: 41 pass / 0 fail |
| `im-io-group-ui-final` | Owned group UI: 5 pass / 0 fail |

Root also built the normal `maichat` application and five validation targets
with exit code 0, including its PE dependency check (reported as `3/1160`).
This receipt records Root's centralized execution; this worker did not run
builds, tests, GUI, devices, or Git mutations. These are owned tests and build
checks, not a claim of Windows/Android real-account UI acceptance.

The verified product snapshot was `RemoteIMApplication.cpp` SHA256
`8deb30a6ca87674aeb7a025f49fb020b569ab5d3f45a2115330908e0abf75949`,
header `bc7755c4d9c8eba28b806d37dc7ebd945f0d80133382f24e87c5464b80411ca5`,
database implementation `f9e66a1965c0cd75ae700b148b8af7b0a3aa5a94c8229e80300e5f8da13603bd`,
database header `93e1f08efb7637511ef6439c2c97fee839c71b27b22f41a403e87208d6ec4b9c`,
and `main.cpp` `e9277c21f639458904398543806b7af2b714f79d6792736ec1118f979253c4f5`.
Root owns the following independent A/B commit and its source/artifact ledger.

Tool reducer restore/card/frame SQL remains the explicit next phase. No phase C
product change is included in this A/B receipt or its frozen source snapshot.

## Final fence follow-through control

Before committing A/B, independent review extended the same owner-change case:
after the original-file row committed and the old fence failed, a newly captured
source still waited forever for sequence 1. Root reproduced this as 2 pass /
1 fail in `im-io-fresh-fence-red-native.txt` (binary SHA256 prefix `737b8fca`).
The SQL row and zero old UI events had already passed before the fresh-fence
assertion failed.

Durable pending counts and parsed-batch markers now settle against their
captured SDK account, connection and raw generation even if profile query
authority changes. Only UI publication remains gated by the original profile
query/peer epochs. The existing serialized marker still executes after accepted
original-file writes; no counters are cleared or prefixes fast-forwarded.
The owner-change case additionally holds a fresh fence for 60 ms while the real
INSERT is blocked, then requires its successful completion after commit, plus
successful subsequent fresh fencing and zero old UI publication throughout.
The verification snapshot listed above predates this final follow-through fix;
Root reruns and records the final source snapshot before committing.

Root completed that rerun in `im-io-fresh-final-*`: full application 72 pass /
0 fail (binary SHA256 prefix `f2c7921c`), Host 29 / 0, group history 16 / 0 and
owned group UI 5 / 0. The unchanged database snapshot retained the earlier
41 / 0 result. The original fresh-fence RED was 2 / 1; GREEN retains the 60 ms
pending assertion while real SQL is held, old UI events/state all zero, the
independently confirmed original-file row, and both fresh fences succeeding
only after the accepted write/ordered marker completes.

The final application source SHA256 is
`7959d813d615ca12ff9184d0e1a15c025cf051775cd544769035e7735f0a98f0`;
the application header remains
`bc7755c4d9c8eba28b806d37dc7ebd945f0d80133382f24e87c5464b80411ca5`.
The final application fixture is
`0d4b896cd7dcf4815676f40194dc319e38b9c7ecb50bbe40631e05cf626bb80b`.
Root also rebuilt normal `maichat` and five validation targets with exit code 0,
including the PE check reported as `3/1160`. This closes A/B verification only;
the separately authorized tool SQL/presentation phase begins after Root's
independent A/B commit.

The new application fixtures observe actual owned SQLite statements and VFS
opens, hold worker SQL, and sample a 5 ms heartbeat over 60 ms. They cover startup
metadata and private durability/clear ordering. Additional owned cases cover
early readiness, duplicate unread ownership, raw metadata fences, rejected
INSERT, original-file durability after account change, and private send ACK
publication. These added cases have not been run by this worker. Root owns all builds, test runs,
GUI acceptance, source/installed-process verification and commit. This worker
does not run those commands. Real Windows/Android acceptance remains pending
until recorded by Root.
