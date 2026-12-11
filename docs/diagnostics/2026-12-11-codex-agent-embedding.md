# Codex Agent embedding: shared conversation boundary

2026-12-11. User explicitly selected `wanhongqing123/codex` branch `maichat/agent` and requested one presentation/protocol layer with IM, MaiAgent and trimmed Codex adapters. Local Codex checkout is clean and switched from `feat/native-probe-brand-identity` to the existing `maichat/agent`; both pointed at `ae5b4edbadaf62760a69d7a829eff2d15cae958e`. No branch was created and no historical branch deleted. MaiChat remains on main.

User correction in this session: retain the third-party Codex backend's existing MCP capability. The earlier proposal to remove MCP is superseded. This exception does not require MaiAgent or the shared presentation/protocol layer to implement MCP.

## Target shape

```mermaid
flowchart TD
    UI[Shared IM / Creator presentation] --> P[Typed conversation commands, events and capabilities]
    P --> I[IM adapter]
    P --> M[MaiAgent adapter]
    P --> C[Codex adapter: in-process C ABI]
    I --> SDK[Existing IM transport]
    M --> MA[Existing C++ MaiAgent]
    C --> RS[Trimmed Rust Codex engine]
    MA --> H[Shared host tool, filesystem, media and permission services]
    RS --> H
```

IM is a transport-backed conversation source; it does not pretend to be an Agent. Agent-only commands are gated by declared capabilities. UI consumes the same message and event presentation contracts for all three sources.

A protocol command/event includes original source/account/session scope, request/turn/message/part IDs, generation and sequence as applicable. Commands cover send/steer, interrupt, paged history, tool detail, approval, question answer and attachment preparation. Events cover accepted input, message/part lifecycle, text delta, tool lifecycle, pending approval/question, usage, terminal success/failure/cancellation and history page results. Unknown/unsupported operations remain explicit; an IM send receipt is not an Agent turn-completion receipt.

The protocol layer is an in-process typed API, not a new server or socket protocol. Qt/Swift/Kotlin presentation does not depend on Codex Rust structs, SDK DTOs or MaiAgent storage records. Existing concrete ConversationMessageView stays the presentation entity. Existing per-source adapters become implementations of the shared source contract, rather than replacing real source identity with display IDs.

Each session persists its selected engine and owns one authoritative history store. UI projections are derived, not a second execution/state machine. Do not mirror MaiAgent and Codex databases to keep two engines synchronized. Switching an engine requires an explicit new-session/import operation with provenance, not silently replaying another engine's tool/approval records.

## Actual dependency findings

The current `native-library-probe` directly depends on `codex-app-server`, `codex-arg0`, `codex-protocol` and Tokio. Its exported stdio runner starts app-server and owns process stdio; it is explicitly documented as a feasibility probe, not a production embedding SDK. Preserve its earlier build/device receipts as historical evidence; do not relabel it as the trimmed engine.

`codex-core` exposes `CodexThread::submit` and `next_event`, and ThreadManager startup APIs. It also directly depends on `codex-app-server-protocol`, `codex-exec-server`, `codex-mcp`, `codex-rmcp-client` and model HTTP clients. `codex-core-api` reexports app-server notifications and MCP types, so its facade alone does not establish the required product boundary.

A local manifest traversal (runtime dependencies only, conservative union including optional/platform edges, excluding dev/build dependencies) found 140 reachable local packages from the probe, 109 from core, 113 from core-api. These are not Cargo-resolved platform closures or binary-size measurements. Raw adjacency/closures are in task cache `.cache/codex-embedding-20261211/dependencies.json`.

## Pruning decisions

| Component | Required treatment |
| --- | --- |
| TUI, terminal rendering, CLI front ends, SDK/test clients | Exclude from production embedded targets; remove workspace/packaging references before deleting source directories. |
| app-server, daemon, transports and remote/server clients | Remove from the embedding entry point and final product dependency closure. No stdio RPC or independent Agent process. |
| app-server-protocol | Identify and move the few neutral core types to neutral protocol crates, or map at the adapter boundary; do not expose server notification types to shared UI. |
| `codex-client`, API/HTTP/WebSocket/provider clients | Keep the subset required for direct supplier model requests. A package named client is not sufficient evidence for removal. |
| MCP clients/servers/extensions | Retain the third-party Codex backend's existing implementation and required dependencies per explicit user instruction. Preserve its configuration, tool/resource discovery and execution semantics behind the Codex adapter. Shared UI receives ordinary conversation/tool/approval events; MaiAgent does not gain a separate MCP implementation. |
| exec-server / sandbox helpers | Inspect execution, approval and platform isolation responsibilities before cutting. Route allowed host capabilities through shared in-process host services. Unsupported mobile shell/sandbox capabilities remain explicit. Do not substitute an unrestricted shell path. |
| tools, filesystem, media and approvals | Reuse host service execution cores and authorization. Neither adapter may convert a display event or imported history row into an approval grant. |
| logging, signals and process startup | Per-instance callbacks and explicit lifecycle. No process stdio takeover, exit, signal-handler installation or global environment mutation during an ordinary Agent call. |

## First implementation boundary and acceptance

1. Inventory actual operation/event/history/tool/approval mappings against the existing protocol implementations. Define the neutral source contract with ownership, cancellation, backpressure and capabilities before moving host call sites.
2. Expose a normal Codex in-process embedding API using the engine, with explicit create/destroy, submit/cancel and bounded event delivery. C ABI buffers have explicit allocator/free rules; no Rust/Qt types cross it, and no panic crosses it. Keep the stdio probe separate.
3. Cut app-server/TUI/host-communication client front ends from that target's resolved closure while preserving the Codex MCP runtime and supplier clients. Audit shared dependencies so removing the host server does not remove MCP functionality. Record each preserved dependency and reason. Avoid deleting repository folders before the target is buildable and audited.
4. Map MaiAgent and IM adapters to the same source contract and preserve current shared message row, fragment selection, media actions, lazy tool details, divider and history-anchor contracts.
5. First owned acceptance: one session sends through a fake supplier transport, streams text, invokes a shared host tool, waits for approval, answers a question, cancels, resumes history, and survives instance destruction. Check source/account switching and late events. No paid request or real account/chat read.
6. Mac/iOS builds are this collaborator's responsibility; Windows/Android consume the same source with independent receipts. Compile/link success alone does not establish engine behavior on a device.

This record establishes the requested architecture and measured source/dependency baseline. No Codex source has yet been deleted, vendored into MaiChat or claimed to be production-integrated. New transitive third-party dependencies require their own inventory under the existing repository policy; user authorization names Codex, not arbitrary unrelated additions.

## Actual implementation checkpoint

Codex branch `maichat/agent` product entry commit `2b42af09c7`: new
`codex-rs/maichat-agent` uses real core manager startup, independent command/event
endpoints, original submit/interrupt and exact-registration shutdown. It has no
app-server transport entry. Pinned Rust1.99.1 `cargo check` passed. Resolved
macOS normal dependency audit rejects TUI/CLI/app-server runtime packages and
confirms MCP/model clients remain; shared app-server-protocol types are explicitly
retained for now. This is a Rust library API, not a completed C ABI/UI integration.

Owned no-model engine lifecycle passed1/0 after explicit no-executor environment
configuration and the upstream test harness's8MiB host/worker stack + pinned-root
future. Keep the original missing-runtime-path failure and Tokio default-stack
SIGABRT, plus the preliminary Homebrew Rust1.96.1 compile failure; no third-party
source was patched to hide them. Existing native probe receipts remain historical.
The owned lifecycle verifies no model turn, shell, MCP server or device workflow.

`MaiChat/Conversation` now contains portable neutral commands/events/source port,
a delivery binding with cross-object unique generations, and the MaiAgent message
projection. Standalone native C++ build and two owned controls passed2/0. It is
not yet wired over the existing UI/source adapters. No production process or
user account/chat was accessed. Native ABI, runtime model/tool controls, actual
source adapter migration and target-platform integration remain ongoing work.


User clarified authentication while implementation continued: Codex/ChatGPT
login is not acceptable. MaiChat owns account login, selected model route,
supplier credentials and refresh. The earlier API prototype's default
`AuthManager::shared_from_config` path is superseded and being removed. No
production account or credential was used by the earlier owned startup tests.
The new entry requires a host credential provider, disables ambient auth
fallback, and binds native callbacks to the captured account generation. Model
credentials are not passed through command JSON. The selected fork currently
accepts only Responses wire protocol (`model-provider-info::WireApi`); unsupported
MaiChat model protocols must fail explicitly rather than switch providers or
introduce a model proxy. MCP server authorization remains separate from the
prohibited Codex/ChatGPT account-login flow.

## Host-only credentials and native adapter checkpoint (2026-12-11)

Codex source checkpoint: `6675191383` on the requested `maichat/agent` branch.
The loaded ABI3 test artifact was built from these runtime inputs before the
README and whitespace-only capture-test formatting changes, not from a new
post-commit rebuild. Source artifact identity is retained in the owned evidence.

Reproduction/expected result: provide an owned MaiChat account-generation-bound
credential, place a different valid credential in an isolated Codex `auth.json`,
start the original Core and submit to a local Responses fixture. Only the host
model/credential may reach that endpoint. Revoking the provider, failing refresh
or replacing it with a failed provider must not reuse the prior cached credential
or consult Codex login storage. No real account, paid endpoint or user window is
part of this control.

The prototype's ambient constructor is replaced by a mandatory host provider and
a host-owned fail-closed AuthManager mode. The legacy mode outside this entry is
unchanged. Codex-specific ChatGPT Apps/identity entry points are disabled; generic
MCP remains in the original runtime. MaiChat keeps one account/model credential
cache and acquisition service; forced refresh reports genuine success separately
from an older key retained for ordinary callers. Model keys never enter command
JSON. Host callback lifetime is fenced through successful native destroy.

Actual results on macOS arm64, Rust1.99.1 and native Qt6.12 Release/min14.4:

- SDK host-auth, Core lifecycle, native lifecycle and direct supplier controls: each
  1 passed, no failures (`host-auth-abi3-final.txt`). Legacy external-auth unit
  controls:9/0 (`legacy-external-auth-lib-final.txt`). Two preliminary invocations
  selected a nonexistent test target and then a filter matching0 tests; neither is
  counted as compatibility coverage.
- Real loaded ABI3 library -> C++ host credential bridge -> original Core -> local
  fake supplier -> neutral conversation events: native host/source suite7/0,
  including detach/A-B-A, consumer deletion inside delivery and runtime-owner
  deletion, and failure/reopen after a delivery budget overflow. The native Qt
  callback queue and source projection queue both have byte/count bounds; overflow
  invalidates pending projections rather than publishing a partial transcript.
  The owned poison auth file remains unchanged. Test-child-only
  NO_PROXY covers loopback; no global/application proxy setting was changed.
- Neutral C++ protocol/projections/credential bridge4/0; captured original Codex
  message events, an actual MaiAgent message and an ordinary IM message all
  enter the same concrete message row via one neutral factory3/0.
- Shared row62/0/1 original opt-in screenshot skip; actual ordinary IM layout
  controls12/0 and Creator shared row9/0. Existing real-service host credential
  acquisition/refresh/cancel/logout controls6/0. Normal App build exits0, and the
  configured presentation-link audit still finds no upward App/Agent/SDK edge.

The native library is an unoptimized development artifact, not a release size or
performance result. Original compile, stack, local proxy and incorrect test-command
failures remain under `.cache/codex-embedding-20261211/`. The QtNetwork include
experiment failed because this existing Qt build has no Network component; the
passing fixture reuses existing httplib test infrastructure without adding a
library. Normal App source is built but no user's running App was controlled or
updated. UI backend selection, complete source migration, native approval/question/
history/tool detail bindings, vendored reproducible product input and mobile/
Windows validation remain outstanding; this checkpoint is not whole-task closure.

Storage follow-up: user reported low Mac space. Verified no active compiler, then
locked the dev-small Cargo output and removed only this task's incremental cache
(entries all created2026-12-11). The16,481,403,559 logical bytes removed increased
actual free space from4,979,314,688 to20,335,845,376 bytes. Linked libraries,
executables, source, original evidence and release packages remain. Inventory:
`.cache/codex-embedding-20261211/incremental-cache-cleanup-20261211.json`.

Input receipt follow-up: original UserMessage `client_id` supplies the host request
ID, paired with the actual Core item ID. Receipt and message have separate strictly
advancing delivery ordinals; no optimistic submission or turn completion is used
as a delivered-message identity. The captured Core fixture is checked through the
real neutral binding, and the dynamically loaded Core control checks the matching
original user item ID.

To prevent cache regrowth, Codex follow-up `b2c2e86ea0` changes only the compact
`dev-small` profile's `incremental=false` and its README. Cargo offline/locked
metadata parsing succeeds; no new build was run merely for this profile setting.
The ABI3 artifact still has its honest667519 runtime-input identity. A later disk
read showed37GiB available; only the14.3GiB increase in our before/after cleanup
receipt is attributed to this task, rather than unrelated concurrent disk changes.

Native delivery-gap follow-up: the original SDK's bounded serializer already emits
`native_event_too_large_resync_required`; the C++ projection had treated that as
an ordinary request error. It now preserves the resynchronization classification
and invalidates pending source work. Later Core snapshots/task completion cannot
claim successful delivery across that gap. Ordinary request errors keep their
existing nonfatal behavior. Same owned scalar-envelope + captured real Core
fixture on parent7ab395a14 reproduced2/1, then byte-restored fixed files rebuilt0
and native host/source suite passed8/0/2207ms. This is a source-adapter control,
not a real oversized-model/device reproduction. Original logs and the restored
file SHA inventory remain in `.cache/codex-embedding-20261211/native-gap-control/`.

Actual window credential factory controls (2026-12-11): the lower-level bridge
controls did not test MainWindow's mutable acquirer slot. With the real window
factory, owned FakeQrServer/auth components, isolated settings and a memory Agent
store, reinstalling a provider after same-account login let the old bridge use
the replacement provider (2/1 RED). Capturing the original callbacks fixed login
replacement, but clearing the host service still left those captured callbacks
usable (second2/1 RED). The factory now captures a unique installed-service
identity as well as the original auth-lifetime callbacks. Reads/acquisitions
check that identity; replacement/clear revokes old bridges without creating a
second key cache. Ordinary rotation within one installed service remains live.
Missing service yields no bridge. Final real factory/auth controls9/0/1784ms;
normal App build0. Current production logout exits the process; this is an owned
public-factory lifetime control, not evidence of real-account/device leakage.

Loaded native Core controls now include a supplier401 followed by the host-only
refresh callback and a second request using the refreshed host credential. Both
Codex's isolated auth.json and test-child OPENAI_API_KEY/CODEX_API_KEY contain
different owned poison credentials. Only host credentials are observed in
Authorization, never model request bodies; auth.json remains unchanged. Native
host/source suite9/0/3207ms, including exactly one host refresh and two model
requests in the401 case. This uses the same825121e7 development dylib; it does
not relabel that artifact as a new build. Logs are `host-native-401-and-poisoned-env.txt`,
`host-factory-login-replacement-red.txt`, `host-service-revocation-control-red.txt`
and `host-binding-lease-final-green.txt` under the owned cache. No paid provider,
Codex/ChatGPT login, user window or real conversation was used.

## Original paginated history bridge (2026-12-11)

Fork aeed438f3f adds `history_page` to the ordinary Rust API and the same native
command. Core's existing ThreadStore.list_items owns the read/cursor validation;
no connection, schema, secondary store or persistent history cache is added. New
native-created threads request Core's original Paginated mode. Legacy/unsupported
stores fail explicitly without migration or an invented empty page. Reads are
bounded to1..150 original items and4MiB preparation input. Display projection
retains item/turn IDs, exact lifecycle times and original older-page cursors while
omitting raw tool fields, private paths and reasoning. Each common UI page is
ordered oldest-to-newest; no history snapshot creates an input receipt or turn
completion event. Optional ABI3 capabilities bit2 prevents an older library from
advertising unsupported history.

Owned real-Core local supplier turn + one-item page + original cursor older page
passed1/0; history privacy/identity controls2/0, plus host-auth/lifecycle/native
lifecycle each1/0 in the SDK suite. Captured actual store envelopes are retained
in Conversation/tests/fixtures/owned_codex_history_events.json and consumed by
the common C++ projection controls (4/0 total). A real loaded new library then
exercised the same two pages through DesktopCodexConversationSource in both
ordinary and401-host-refresh cases. Full native host/source suite10/0/3061ms
includes old-history-result rejection across close/reopen. Poisoned login file
and test-child API environments remain unused; no paid model or user data is read.

Pinned base input updated in third_party to the same aeed revision. External
registry/Git crate identities/checksums are byte-identical; no1.3GB vendor copy
was made. Empty owned Cargo source cache, offline/locked, actual product path
check passed0/2m51s with the existing warning unchanged. Compiled dev artifact
still requires its separate SHA receipt; no release/GUI/device acceptance is
implied. The initial format/test invocation used the outside repository working
directory and failed to find Cargo.toml; it is retained separately and not
counted as a code failure.

This completes the history bridge control only. Product backend selection,
original live approval/question handles, tool-field reads and complete UI/source
migration remain active work; do not announce overall Codex integration complete.

### Live questions, session resume and common source host (ongoing)

Reproduction/expected flow: open Creator, choose the explicit Codex entry, send
an owned text draft, answer an original live Core question, switch to another
source and back, then recreate the account backend and reopen the same original
thread. The first page must be readable without another model request. Failed
submission preserves its draft; an expired/old-account prompt cannot submit an
answer. Loading/parse work stays on existing workers. No real user conversation,
provider account, desktop window, shell or paid model request is used by these
controls.

Fork6af4e6fa77523650347e2a606978a85e8be4da63 adds bounded original question handles,
catalog and original-store resume. A genuine RED exposed that `load_history`
rejects native Paginated threads (`unsupported operation: paginated_threads`).
The adapter now uses Core's documented `load_latest_model_context`; Core retains
writer acquisition/revalidation. The same native supplier test is GREEN0.77s.
The first compile failure (ThreadId has no FromStr) and a loopback run accidentally
using the current proxy (503) are retained separately. The corrected owned
loopback environment affects only the test child.

Original question `ReplyTo` handles are bound once. Answers map ordered UI fields
back to the original question field IDs; wrong counts do not consume the handle.
Stop/withdrawal closes the original handle, removes the UI prompt and rejects
replay. Serialized history has no reply handle. Full SDK suite: history2/0,
host-auth1/0, lifecycle1/0, native lifecycle1/0, supplier/catalog/resume1/0 and
live question answer/Stop2/0. No dependency version/source/checksum changes.

Qt native host/source controls11/0/6037ms include a real two-request question
continuation and host-only401 refresh. Expanded owner-recreation controls
11/0/5601ms close the original runtime, create a new account backend over the same
owned store, obtain the original catalog ID, resume it and render original
history through ConversationSourceView without another supplier request. The
first expanded harness used QCoreApplication and failed on QWidget construction;
it was corrected to QApplication with the owned offscreen platform, not a
product GUI operation.

The new protocol-only ConversationSourceView uses the existing message rows,
composer, divider and host action binder. Rows have source-scoped real message
and part identities; equal part IDs from different messages stay separate.
Text updates preserve row/action objects. Draft clearing requires the original
input receipt and never clears subsequently edited text. Question selection,
retry after rejection, expiry, A/B/A and worker-after-view-deletion controls
passed7/0/184ms before the viewport sizing follow-up. The common composer code
was not changed; its sole library owner moved downward to the presentation
archive. Six existing offscreen Mac drag fixture cases expect a proposed Move
before delivering an event but Qt proposes Copy; the original15/6 receipt is
retained and is not relabeled a full pass.

Creator wiring is still being verified. Native module packaging, approvals,
execution environments, broader source migration and actual target UI acceptance
remain unfinished; this checkpoint is not overall feature completion or release
acceptance. Normal desktopApp build succeeded at the initial entry checkpoint;
newer source/view controls and flat-source compilation are recorded separately.
No user App was installed, stopped, restarted, foregrounded or operated. Existing
5.0.9 release/tag/assets and unrelated work remain unchanged.

### Original local executor and ordinary host entry checkpoint

Fork912c42e083a481f4c26c5a33661e542921fc0c63 adds the trimmed
`maichat-codex-helper` binary and original default-mode questions. The helper
only re-enters original filesystem, patch, argv0 and platform sandbox functions;
it creates no Agent manager, model, account, login, TUI or app-server. The native
Agent stays in the MaiChat process. This is a tool executor child, not an Agent
service/RPC architecture. Host startup supplies the real bundled helper path;
there is no fake executable or silent unconfigured-local fallback.

Exact SDK suite after the question publication fence:14/0 across history2,
helper4, host-auth1, lifecycle1, native lifecycle1, supplier/store2 and
question/tool3. The real local command exits0, its output reaches the next owned
supplier request, and the assistant continuation completes. One previous full
round had a44.62s local startup/completion timeout; the raw failure is retained
in `helper-and-original-core-sdk-suite.txt`. The same two-instance control and
subsequent complete rounds pass without weakening assertions. The timeout has
not been reproduced or attributed to a confirmed product root cause.

The pending-question metadata replay and close notification now publish under
one original-handle registry fence. A reopened view cannot be sent a captured
snapshot after that registry has published withdrawal. No history can create a
reply handle. Actual local tool events also feed the portable projection control:
real item IDs and Running/Completed states survive, while raw command/output
remain outside ordinary metadata text. Portable protocol/credential/projection
controls4/0. External locked package versions/sources/checksums remain unchanged.

Normal desktop CMake now builds the flat pinned library and executor, offline
with Rust1.99.1, and copies both into the existing App build. The default product
profile is optimized release; this owned cache explicitly uses dev-small and is
not a release-size/optimized-product claim. Cargo incremental snapshots remain
disabled. The copied macOS library ID is relocated to@rpath and ad-hoc signed;
the helper is separately ad-hoc signed. Both Mach-O deployment targets are14.4
and strict signature checks pass; no older macOS runtime acceptance is inferred.
The retained crate notices are collected into a9,203,750B bundle for1084 packages,
without copying dependency sources into the product. Dependency audit still
excludes frontend transports/clients and retains generic MCP/model clients.

Owned normal-bundle host/source controls13/0/8247ms include the actual bundled
local environment, owner recreation, live question continuation,401 refresh,
source epochs and the failed-transcript Stop routing gate. The latter proves
routing only when using its no-handle fixture; actual Core Stop/expiry is a
separate real SDK control. Source-view controls9/0/321ms cover draft/IME behavior,
question retry/expiry, equal part IDs, queued delivery after destruction and
history finishing after newer live/removed content. History responses are
request-fenced and never rewind an already observed live body or reintroduce a
removed item. Sidebar controls6/0/217ms preserve distinct local/Codex identities.
Host account-service controls9/0 and the prior IM/Creator layout controls10/0
also pass on this source checkpoint. Creator common-row controls remain17/0.

Two stale test references were corrected with parent-product evidence retained:
`agentQuoteAction` no longer exists in HEAD's shared-row implementation, so the
retained-page fixture now observes the actual original common row and keeps its
A/B/C/A identity/visibility assertions. Sidebar color expectations still named
the old palette; exact normal/hover pixel assertions now use HEAD's existing
neutral colors. No product palette was changed to satisfy these fixtures. Their
initial9/1 and3/3 failures are retained separately.

An unrelated self-Agent registrar refresh now preserves the Codex engine AND
its source page when the authenticated owner is unchanged. It retains draft,
row objects, selection and original pending handles instead of implicitly
stopping work. An account mismatch discards that page/owner. Two owned host
controls pass4/0 including init/cleanup, with no native engine or real account in
those fixtures. Native owner/store recreation is tested separately above.

MaiAgent C++'s eight existing suites all exit0 using owned canonical temporary
directories; `console_e2e.py` also exits0 with all checks. No C++ Core storage
source was changed by this checkpoint. All raw receipts remain under
`.cache/codex-embedding-20261211/`. Completed source-export staging copies are
removed only after their manifest inventory and flat-source check are retained.

The complete task remains OPEN: approval dispatch/UI, authorized lazy tool
fields, host model selection and broader source migration still need completion
and verification. User-window/native GUI, installation/restart, physical iOS,
Windows/Android and optimized release acceptance are not borrowed from these
Mac owned controls. No version/tag/release asset was created, replaced or
uploaded, and no running user App was operated.

### Active-stream return: owned RED to GREEN

A controlled real supplier stream now reproduces A→B→A while A is still
running. The actual shared row first paints `Owned prefix `; a second real
native thread B becomes selected; an independent typed source observes
`middle ` while A is detached. Returning to A must display both fragments
before the supplier is allowed to finish. Parent behavior fails2/1 at that
assertion and the screenshot shows only the user row. This is a data baseline
gap, not a missing repaint: the text was already observed from the real Core.

Forkd74fcd453b4410006b71701e6aa108ef0c042279 adds a bounded current-turn display
projection in the native event pump, not a second durable history or execution
state. Snapshot and Core-event publication share one fence. New sources wait
for their uniquely correlated baseline, discard earlier deltas, install the
baseline, then consume later deltas. Completed history remains in the original
store. Snapshot values cannot create input receipts, terminal success, question
handles or permission grants. Current-turn display is bounded to150 items/4MiB;
unknown/over-budget state returns explicit resync failure, not truncated data.
The private native UI callback excludes unused raw/reasoning/hook/output-delta
streams; ordinary Rust Core event delivery remains unchanged.

The identical real stream control passes3/0/4726ms: the away-generated fragment
is visible before final completion, final text has no gap/duplication, and exactly
one supplier request was made. Both owned screenshots were inspected. SDK suite
now16/0 (including two projection privacy/budget controls); full native Qt suite
passes14/0/7854ms against the new library. A further generic-view control ensures
a display snapshot and an older turn outcome cannot admit/clear a newer draft.
Only the original input receipt for that request can clear it. Delivery failure
also keeps the explicitly requested interrupt route available, while new work
stays blocked. These are owned controls, not operation of a user window.

This closes the reproduced active-stream return gap. It does not close the
remaining approval/tool-field/model-selection/source-migration work or optimized
release/native-user-window acceptance. No new release/version or installation.


### Original live approvals (2026-12-12)

Fork e284ac1f84a2bbb03f8a1a68f29e45b18090b750 is pinned in the flat
tracked source; external locked versions/sources/checksums are unchanged.
Command, patch and permission prompts bind their original Core callbacks. A
process-local nonce omitted from serialization distinguishes retries even with
the same call and turn IDs. Core atomically claims the original registration;
the adapter cannot manufacture a grant from metadata or history. Invalid choice
keys retain the handle; replay and Stop-expired decisions fail. Dropping an
unused handle releases its original wait. Existing policy/persistence and queued
decision semantics remain in the original Core.

The common row shows bounded approval details and original offered choices.
Controls outside an existing tool row deliberately have no backend message ID.
Pending controls are re-queried from live handles after source reattachment;
old source action leases stay expired. Queuing a choice is not success. Only
the original closure notification removes the control. A new unpersisted native
thread reports history_ready=false; it no longer flashes a failed history read
or an empty live-control pane before a first stored turn.

Owned native supplier controls execute an actually approved local command,
observe its output in the next direct supplier request, and separately Stop
before command launch. SDK18/0; protocol380/0; new bound-patch callback control
1/0 plus existing patch cancellation1/0, elicitation19/0 and guardian authority
2/0. The unoptimized Core test initially overflowed its default test stack;
those failures are retained, and the final owned wrapper uses explicit8MiB
threads matching the native host. It is not a product stack-regression claim.

Normal App build from the pinned flat source exits0. Full desktop native/source
controls15/0 and generic view12/0 pass against that bundled library and real
helper. Shared canonical row65/0/1 existing opt-in image skip and portable
protocol/credential/projection4/0 pass. The owned clean approval screenshot was
inspected; localization subsequently changes only prompt/choice labels. Actual
patch/permission end-to-end UI, optimized release, physical devices and the
user's native window are not inferred from the command control. No user App was
stopped/installed/launched, and no version/tag/release asset changed.

The task remains OPEN: tool-field reads, host model configuration and remaining
source/page-state integration are still being implemented.


### Explicit tool fields and retained source pages (2026-12-12)

Fork049f062b2432412f8085c7fc28e303991b913325 is flat-pinned without any
external dependency identity change. Explicit tool-field commands read the
original store by its actual thread/turn/item IDs. Only public stored command,
MCP and dynamic-tool fields are mapped; ordinary metadata/history still omit
raw inputs/output/paths and reasoning. Each page is256..32768B and UTF-8 safe.
Its opaque continuation binds original target, field and update ordinal; a
changed revision or wrong turn fails instead of combining different output.
No model request, DB connection or tool execution is added by a field read.

The common tool card dispatches only on explicit field action. At most8 reads
are pending, each field retains at most256KiB, and active prepared fields share
a4MiB display budget. Metadata updates preserve row identity/expansion; a tool
state transition invalidates old in-flight pages. Invalid requests preserve a
retry from the beginning. Source/account changes expire all old callbacks.
SDK19/0 includes the original real local command, later original-store output
lookup and wrong-turn rejection; the UTF-8/revision/field/owner cursor control is
separate from that actual native/store path. Portable projection suite4/0.

ConversationSourceView now uses MarkdownView's existing take/restore page API.
The same body widgets, selection and reading position survive A/B/A. Only
display/layout observations survive: actions are rebound once per activation,
old leases stay invalid, live approvals/questions are re-queried, and tool
fields restart their original-source read. The4 inactive page /16MiB estimated
cost /10-minute bounds are conservative UI retention limits, not process RSS
claims. Another account and explicit owner detach discard inactive pages.
A retained history cursor is preserved while the fresh head is reconciled.
Current-turn baseline synchronization and late-history/tombstone fences remain
in force; retained display is not a durable replica or grant source.

Normal App build exits0. Bundled library/helper native/source suite15/0/11060ms
includes clicking the real shared output button after an actual approved
command; the original output appears and supplier request count stays2. The
owned screenshot owned-explicit-tool-output.png was inspected. Generic view
14/0/239ms includes unchanged body/selection/scroll and permanent expiry of old
action leases, plus late/wrong-target output rejection. Initial helper counting
of retained/standalone controls failed12/2; the active timeline plus separate
identity-less live-control lookup is now explicit and those raw failures remain.
No actual user window, account contents, clipboard, paid supplier, installation
or release asset was operated. This is not optimized release or Windows proof.

Remaining task work includes host model selection/configuration metadata and
the remaining source integration/target-platform acceptance; these results
do not make the whole embedding task complete.


### Host model semantics (2026-12-12)

Fork4eae620652a4d95570611183fe4b9d7bfdf5c749 is now flat-pinned. The native
startup applies the selected MaiChat model's effort, supported efforts, context
window and image capability after the original Codex config loader. The
original models manager receives that selected metadata, preserving original
Core prompts/tools. This also fixes an evidence-backed boundary: setting only
Config.model_context_window is insufficient because the original unknown-model
metadata caps it at272000. The owned1048576-token catalog control checks the
actual model max, not merely the requested override. An unconfirmed extra
reasoning.summary key is not inferred from effort support. Missing host effort
does not reuse a stale Codex file choice. The backend title now reads its actual
fixed configuration, not a later self-Agent default.

SDK20/0 includes real direct supplier requests asserting high effort and no
unconfirmed summary parameter, plus the separate file-default/actual model
metadata control. Normal flat-source App build0; real bundled library/helper
Qt source/host15/0/10547ms verifies the same effort over actual requests. Two
owned registrar controls4/0/975ms preserve the same view/owner and discard a
different account. These do not claim dynamic model/provider switching: that
work remains open and must bind each original root to its own host credentials,
without replacing another running root or sending a provider the wrong key.
No C++ MaiAgent Core, version, release asset, actual user App or paid supplier
was changed/operated. New fork root-credential work is still uncommitted and is
not included in this pinned checkpoint or these test counts.


### Account storage and actual bundled-library correction (2026-12-12)

Forkcd306af9ddbc4e79b1f4f00a071e37343d5cc512 is flat-pinned, with unchanged
external dependency identities. Core root admission accepts a host credential
object without serializing it; children/internal sessions cannot override their
captured parent's auth. The SDK binds all start/resume configurations to the
manager's initial account root. One original manager/store serves two real
supplier roots; the owned control verifies A/B credential routing, B close and
same-ID resume, three actual requests and exactly two ordinary catalog threads.
SDK21/0; original Core bound-approval1/0, resumed-parent auth inheritance2/0 and
hidden-internal1/0. All3204 Core unit cases compile; only those four run here.

The first two-supplier control exposed a separate integration omission: the
parent process inherited CODEX_SQLITE_HOME, which is independent of codex_home.
Its catalog unexpectedly included a previous owned-qt-model fixture. Earlier
temporary-home test receipts remain execution/auth observations; they are not
account-database-isolation proof. The host now explicitly sets sqlite_home and
log_dir, checks resolved DB/log roots before init_state_db, and rejects another
account's otherwise valid configuration. A controlled parent-file test uses an
owned external SQLite directory: identical new fixture fails the exact home
assertion before a DB opens, restored code passes; that directory remains empty.
Initial inherited-environment failures and the controlled red/green are retained.
No shared ambient DB is removed/rewritten as cleanup.

A packaging check then found compiler output226284080B contained the new guard
but the App still had its old224952272B library. Cargo's order dependency alone
did not rerun maichat POST_BUILD when only Rust changed. MaiCodexNative.cmake
now adds the real library/helper as LINK_DEPENDS inputs, so normal Make/Ninja
relinks and executes the existing copy/relocation/signing path. This changes no
project version or release asset. The actual App now contains the guard; both
child artifacts verify strict signatures and deployment target14.4. The reused
cache remains explicitly dev-small for Rust, not optimized release acceptance.

The same compiled Qt fixture with the retained old library produces2/1: while
A remains alive, B sees A's committed original thread. This also reproduces with
an owned external SQLite directory, without needing ambient data. After normal
build/deployment, the exact fixture passes; complete bundled host/source15/0/
10435ms and generic view14/0/239ms pass. The owned external directory's entire
file inventory/SHA is unchanged across that final run. No actual user window,
App installation/restart, clipboard or paid supplier was operated. Windows and
older macOS runtime validation are not borrowed from this Mac control.

Native multi-model route callbacks and the model picker are separate uncommitted
work. They are not included in this pin or these counts. The task remains OPEN.


### Host model picker and routed credentials (2026-12-12)

Fork2a008e96b7a3610708ad43814b988051d0e97b5e is flat-pinned with the same
approved external dependency identities. The optional ABI3 routed-create export
accepts only non-secret credential bindings and an approved table of at most16
models. Legacy create rejects routed options. All roots still share the one
original manager/store/execution core; a second supplier does not replace a
running root or borrow its key. Current-root changes stay within the same
credential owner and endpoint; another supplier uses a new conversation.

The desktop Codex+ action uses the existing ActionPopup and the same8-model
offer list as ordinary desktop account routing/local Creator. SourceView uses
the ordinary protocol model/effort values, not Rust types or callback payloads.
Only the original Core settings acknowledgement updates the selected value.
Pending/failure and source changes preserve the composer draft and body row;
controls are disabled while the current task is running. Provider metadata and
key acquisition use the existing host service and login lifetime. No key enters
the protocol, history, option JSON or UI values.

New real supplier controls found two display/resume gaps before UI acceptance:
warm reopen replayed startup's old model, and cold resume reapplied the host's
new-thread high effort over an accepted low selection. Their original failing
receipts remain; the same control now verifies actual settings plus four HTTP
requests through model change and A/B warm/cold reopens. Another controlled
source error previously reached the backend owner's failed signal and could
consume a different pending navigation intent. Parent policy gives2/1; exact
restoration gives3/0 with serial catalog-observation fences, no sampled flag.
Scoped failures now remain with their original source.

SDK22/0; a prior backward-control round had one20.44s direct-supplier timeout
after user-message events. Its raw receipt is retained; focused repeat and the
final complete round pass without weakened deadlines. Like the earlier44.62s
observation, it remains unattributed and is not claimed fixed. Normal flat-source
App build0, then actual bundled library/helper Qt host17/0/13287ms and generic
view15/0/250ms. The routed UI control clicks the real model/effort controls and
Send, verifies actual endpoint/model/effort/key, then a second supplier and
owner recreation. A held credential-acquisition control additionally proves
logout/owner destruction cancels callbacks and retains every borrowed route
context until successful native destroy.

Related unchanged business contracts: account routing/credential/proxy controls
31/0; MainWindow model menu/cancel plus both registrar controls5/0; local/remote
Creator common-row21/0; canonical row65/0/1 existing opt-in image skip; portable
protocol/projection/credential4/0; catalog-source checks5/0. A history observation
fixture initially counted another same-thread UI source's automatic page; it
now correlates the original explicit request IDs, retaining count/identity
assertions. The original failed2/1 UI receipt is kept.

Owned routed-picker screenshots were inspected. Initial clipped model text was
corrected with bounded control widths; the same real model ID remains action
data. All GUI controls here are owned offscreen fixtures, not the user's actual
window. No paid supplier, real conversations, clipboard, user App operation,
version/tag/release asset or mobile product source was used/changed. Rust in the
reused cache is still dev-small; optimized/native-user-window acceptance and
Windows/Android/iOS are not borrowed from this checkpoint.


### Optimized normal App candidate (2026-12-12)

Exact product source561f09bb9ea073b3c87d0ffd6026533dfe4b5b86 with Codex
2a008e96b7a3610708ad43814b988051d0e97b5e now builds with actual Rust release
optimization plus line-table debug information. Reused normal C++ Release cache
and14.4 deployment target are unchanged. Cargo completes0 in15m15s; normal App
link/copy/relocation/ad-hoc signing completes0. All6376 flat base source files
match their recorded hashes; tracked product inputs are clean.

Actual bundle children: library191748432B/SHAa021b4f742198e1a39fe5dbf915c1fbbb17907da0b50443b0c32be96db94c914;
executor21474304B/SHA83b3bda0f8bb2ac575ea8ecad1f6d4a70bfd8d1f2b9a0725bb05debc1d6bae3a.
Both strict signature checks exit0 and Mach-O minOS14.4 is confirmed. The actual
App executable is184599224B/SHAa48671f22a0964cadfce87db5e8c84c7f5653a4ee235017e852bc30f9a185369.
This is a private candidate with unchanged actual bundle version5.0.9, not a
replacement/relabel/upload of the old public assets. Compiler outputs retain
debug information for diagnosis; these sizes are not stripped package claims.

The same prebuilt Qt controls now load those actual optimized bundle children:
full native/host17/0/12868ms and generic source view15/0/257ms. The optimized
owned routed-model UI screenshot was inspected. This is execution validation,
not a product CPU comparison against the previous unoptimized receipts.
Candidate inputs, signatures, exact bytes/hashes and boundaries are retained in
.cache/codex-embedding-20261211/optimized-candidate.json.

Code integration and owned build/control verification are complete for this
desktop entry. Actual user-window/native GUI, user installation/restart, paid
suppliers, Windows/Android/iOS acceptance and notarization remain unperformed.
The existing user desktop restriction remains in force. The release coordinator
receives the exact candidate identity before any required GUI/update choice; no
new version/tag/release asset or actual running App is changed by this task.
