# Shared conversation protocol

Portable C++17 command/event types for IM, MaiAgent and Codex adapters. No Qt,
IM SDK, Rust types, JSON DOM or source storage records appear in the common
header. This module is being connected incrementally; it does not replace the
current product source adapters merely by being built.

`MaiConversationSource` is the ordinary async source port. Backend capabilities
control which commands are offered. Submission receipts, delivered messages and
Agent turn outcomes are separate events. MCP remains a Codex backend capability;
it does not create another UI transport or a MaiAgent MCP implementation.

`MaiConversationBinding` accepts only the active real backend/account/session
scope and strictly advancing event sequences. Generations are process-unique
across binding object lifetimes; A→B→A, clear, and widget replacement cannot make
old callbacks current again. This is delivery filtering, not authorization.
Adapters must still validate owner, permission and cancellation at execution.
An offline local backend may have an empty account identity.

`MaiAgentConversationProjection` maps owned Core message values to the common
message contract. It preserves real message/turn/part IDs and ordering, omits
nonvisual response boundaries, exposes no private reasoning continuation,
uses opaque attachment references and keeps tool fields lazy. Completion time
is copied as metadata and is not interpreted as successful turn completion.

The standalone CMake build exercises queued stale callbacks and a real source
message containing text/tool/media/quote fragments. Native UI, backend runtime
and cross-platform acceptance remain separate controls.
