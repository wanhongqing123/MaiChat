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
