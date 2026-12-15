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

The desktop connector exports only explicitly selected threads. Session Sync
uses a fresh opaque room ID for each grant. Revocation leaves the native
thread intact. Its device channel carries text, task state, stop, single-use
approval and non-secret single-question replies. Friend chats no longer
forward incoming messages to an agent or send automatic session replies.
Existing chat records and imported history remain readable.

### Desktop friend access

After a friend request is accepted, both parties can access each other's
published session directories, including future sessions. Existing accepted
friendships also qualify. The desktop prefetches newly added friends' catalogs
without loading message bodies. Click the name in a direct chat to open the
directory. It updates automatically, retaining the selected room and its draft.
Removing a friend invalidates the room IDs and pending tickets. It leaves chat
history, native threads and already accepted tasks intact.

Session Sync handles the catalog, text history, one-time input tickets and
receipts. Online IM custom elements carry the prompt to the target slot.
Ordinary chat text has no execution semantics. The receiver resolves the
opaque room and ticket using the authenticated IM sender, then submits
only text to an idle desktop conversation using the existing host queue.
The viewer cannot issue an approval, switch models or delete sessions.
Permissions for tools invoked by the owner's agent remain local.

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
