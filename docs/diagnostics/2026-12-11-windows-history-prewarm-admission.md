# Windows history preparation review and admission repair

2026-12-11, Windows x64. Consumed exact `a5a5bccd53826ad8471002a3049259efa54c2f26`, whose MaiChat/MaiAgent product trees equal product checkpoint `6def186d8ab0ddf5648fa944d6060342e4d9897e`. Reused `.cache/r311/src` / `build-msvc`, normal Release/OFF/OFF. This record is Windows-owned verification, separate from the author's Mac receipts. No installed user App, real chat/account/clipboard, paid supplier request or published5.0.9 asset was used/changed.

## Core and source review

Reviewed authority barrier/fingerprint, same-instance token, live Windows HANDLE metadata, delayed prepared consumption, Controller admission and tool-run source/action routing. The token goes through the existing Store mutex and journal read barrier; metadata plus declared session-body sources are fingerprinted, not every JSONL in the account. Fresh PRAGMA data_version/own changes and live path/handle snapshots bound cache eligibility. Unsupported backends remain uncached, actual read/projection/source failures remain errors, and each delayed cache use validates again on the original worker. New tool members route by real message/part IDs, with outer disclosure and member field-read state separated. No second database connection/worker pool or QWidget construction on a worker was introduced.

Actual Windows Core eight required suites plus JournalStore and FilePath:10/0. This includes the new Store same-ID second-store revision/own revision/clear/same-instance tests and journal durable-authority/projection-failure control. Console E2E all checks passed. No source/assertion/TMP change was needed for this Windows run. Full normal App/console/Core/affected UI build exit0 (115.966s). ModelClient group took121.290s; retained raw receipt rather than timing it as product latency.

Initial UI results on the unmodified checkpoint: Row61/0/1 existing opt-in image skip, Controller84/0, actual Creator9/0, Remote details47/0, IM78/0. Existing tests passed but did not exercise the two admission defects below. Local selected native history/prewarm/cold/cache/clear/external-edit/scroll controls13/0; actual native six-tool Local/Remote focus4/0, selected native MainWindow10/0. Counts include setup/cleanup.

## New decisive RED controls

An owned temporary SQLite fixture registers a path-scoped SQLITE_TRACE_STMT gate only for actual background history SQL with LIMIT151. It leaves metadata/ordinary LIMIT41 requests and all nonowned paths alone. The gate releases and joins the original query pool on every exit; no product hook or fake delivery is added.

1. Five owned peers each have60 local messages. Hold real background reads, then select peer5 (outside the four background candidates). The actual pool is2 threads, while `prepareNextPeerHistory` assumed four and admitted two background reads. Logged workers2/background-blocked2; the foreground owner stayed below40 while both background readers were held. The ordinary map budget of four pending requests is not four physical workers.
2. One owned peer has150 messages of20,000 characters. Hold its real background read, select the same owner while it is pending, then release it. Optional150-row preparation fails the conservative8MiB admission. The selected peer remained at its one-row preview because the busy foreground selection had joined that operation and only a different peer's later completion could trigger hydration. With no other peer, it never fell back to an ordinary40-row read.

Both fail on unmodified product source:2pass setup/cleanup /2fail,11.981s. Original logs/binary preserved under `admission-red.txt` and `prewarm-a5-admission-red`. This is a real foreground starvation/preview-liveness regression, not a failed count expectation for the new150 contract.

## Minimal repair and same-oracle GREEN

Only `RemoteIMApplication.cpp` changes product behavior:

- Compute optional background concurrency from the real pool capacity, capped at two and at most maxThreadCount−1. The normal two-thread pool admits one background reader; a one-thread pool disables optional preparation. Keep the existing four-request logical admission and all source/account/clear fences; do not add threads/pools.
- A150-row preparation-budget rejection for the selected unhydrated peer posts one ordinary-page fallback. Recheck connection generation, query generation, peer-clear epoch, current selection and disconnect state when that callback runs. Ordinary40-row errors do not recursively retry through this branch.

Same two controls4/0,0.591s, logged workers2/background-blocked1. Entire IM group now80/0,8.868s, including original150 preparation,40-row continuation,450-row total, deduplication, owner/clear/cancel/worker SQL/heartbeat controls plus the two new cases. Normal App/IM/MainWindow rebuild exit0 (12.001s). Root added no Core changes; the earlier10 Core groups/console evidence remains valid for the unchanged Core tree, not a new execution on the later App-only repair.

## Visual and input identity evidence

Viewed owned native `native-shots/local-six-tool-run.png` and `remote-six-tool-run.png`: source prose, one Shell6 summary and trailing source text/time are present with the shared message separator. Outer expansion materializes6 metadata rows; selecting part3 triggers only its three real field requests in the actual Remote source fixture. Offscreen images had font fallback boxes, so they were not used as Chinese visual acceptance. Native Windows captures resolve that environment limitation. These are fixture panels, not the user's running App or native Mac acceptance.

Raw receipts/builds: `.cache/core-stream-failure-20261208/prewarm-a5-*`. Pin, Core/UI summary, console output, RED/GREEN, payload/fixture hashes, test overlay and images: `.cache/history-prewarm-win-20261211/`. The initial test-only consumer overlay and later App repair are explicit in those receipts: the generic wrapper reports base HEADa5 even while testing the recorded local patch. Do not label a patched binary as an unmodified checkpoint. The checked-in repair/test code is the same normalized input as the GREEN run.

## Boundaries

This is a correctness/admission repair plus source/runtime review, not a claim that100–150 prewarming makes every user click fast. Profiling ran alongside other owned checks and is not a controlled user latency comparison. Remote network prewarming/group150, full installed-user flow and Android default-IME/physical keyboard acceptance remain separate. No version bump, package publication or user-App install/restart. Keep formal5.0.9 immutable. Preserve unrelated Skill WIP rawSHA `9979a53743b8887e6a65dffc1c428fe67ba38f30664e902b1a6e0d47cdbe1822` and existing Qt submodule state. Small owned fixture data/RED/GREEN inputs are retained for the repair's subsequent integration comparison.
