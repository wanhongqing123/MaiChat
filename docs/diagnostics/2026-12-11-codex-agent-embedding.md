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
