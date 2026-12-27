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

## Desktop Creator

The embedded Codex backend requests `completed_agent_messages_only`. Assistant
commentary and final text arrive on individual completed items. Tool items keep
their own start and finish states. Turns supply activity, cancellation and
completion without resending the answer. Reopening a thread uses its snapshot
and ordinary history. The desktop MaiAgent panel displays committed text parts.
The external CLI connector keeps its own transport. Completed public
`commentary` and `partial_answer` items retain their own IDs and separate
adjacent tool runs. Final and unphased answers wait for a successful turn.
A terminal snapshot can repair missing rows but never replays a completed
item. Token deltas alone cannot create an assistant row. For a loopback test
using a packaged CLI, run `run_host_codex_loopback.py TEST_BINARY CODEX_BINARY --steps`
from the desktop tests directory. This uses a disposable home and a local
Responses supplier with two read-only working-directory queries.

The desktop C++ queues retain pending events across slow UI iterations.
Projection work is batched in order. A batch size affects scheduling only.
Native per-command validation and failure reporting remain in effect.

Only live question events redirect the composer to an answer. Text history
has no request authority. Masked fields stay outside ordinary drafts. Local
image input uses owned pixels and a session workspace verified by the host.
The model must accept images. Upon submission the host makes a local PNG
under `.maichat/session-attachments` and passes it as native LocalImage.
The native model request can include a generated local image reference.
Text history shows the image count. The original clipboard path is never
accepted as an attachment ID.

## Multiple clients on one session

`MaiConversationSession` opens its source once and issues a separate
`MaiConversationSource` port to each consumer. The host must authenticate
the participant and resolve the exact account, backend and native thread
before issuing a port. Keep each port on the owner's serialized executor.
Supply a posting function when the underlying source emits on worker threads.

- `Local` preserves the native capabilities. `SameAccount` excludes global
  permission changes, remembered approvals, secret questions and raw tool
  fields. `ReadOnly` permits history reads and does not receive action handles.
- Each port has an independent scope and event sequence. Shared display events
  fan out. History, tool pages and input receipts go to the requesting port.
  A later subscriber can observe current activity and live approval requests.
- Keep the logical input request ID stable across retries, including when the
  transport changes. Matching requests reuse the recorded receipt. Conflicting
  content, in-flight delivery and uncertain outcomes fail without another send.
  The in-memory window holds up to 128 settled inputs with a 4 MiB budget
  (the newest entry is kept). This is not durable across process restarts.
- Close a port to detach its observer. Only the owner shuts down the session.
  Do not automatically resend after an unknown result or expired receipt.

The desktop connector lists and syncs only threads with a recorded
`originator` of `maichat_connector`. A successful local start also admits
the new thread immediately. Titles, previews and previous resumes do not
identify the creator. A filtered page can be empty even when older matches
exist. Each admitted thread has a temporary opaque Sync room. Catalog and history reads do not
resume a writer. Opening a thread, sending input or changing settings may
resume it. Disconnecting revokes the rooms without deleting native history.
The authenticated adapter holds an `OwnerRelay` port for session settings
and decisions. Raw Shell fields remain on the local port. Ordinary IM chats
do not forward messages to an agent or receive automatic session replies.

### Desktop friend access

After a friend request is accepted, both parties can access each other's
published session directories, including future sessions. Existing accepted
friendships also qualify. The desktop prefetches newly added friends' catalogs
without loading message bodies. Click the name in a direct chat to open the
directory. It updates automatically, retaining the selected room and its draft.
Removing a friend invalidates the room IDs and pending tickets. It leaves chat
history, native threads and already accepted tasks intact.

Session Sync carries the catalog, text history, pending approvals and
non-secret single-field questions. IM carries an online custom element with
either literal text or a typed session action. The receiving application
claims a single-use ticket with the authenticated IM sender before using
the owner's normal session handler. The claim determines the target even
for lifecycle commands. Ordinary chat text has no execution semantics.

A friend can continue or stop work, answer a question, decide an approval
and change settings supported by the host. The owner's credentials stay
on that device. Session policy applies to both parties. A change affects
the original thread. Removing a friendship does not undo accepted work.

The first client is desktop-only. It needs the corresponding account and
Session Sync services. See the [service contract](../../services/auth/README.md#好友会话).
No fallback to normal IM is allowed on an unsupported client.

### Local end-to-end regression

With the existing Node dependencies under `services/auth`, OpenSSL and the
desktop build available, run the following from the repository root.

```sh
cmake --build "$BUILD" --target desktop_codex_host_tools_test
node MaiChat/desktop/tests/run_connector_session_sync.cjs "$BUILD/bin"
```

The runner starts the repository's Session Sync service with an in-memory
database, a loopback-only TLS listener and three disposable logins across two accounts. It
uses the built connector fixture and never launches the user's Codex.
