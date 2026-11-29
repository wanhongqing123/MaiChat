# Recurring Session tasks and visible management

The user requests periodic repeated Agent tasks and visible task information/
management in creation center. This extends the existing owner-device one-shot
scheduler; it does not authorize creating real tasks or contacting providers.
An optional user question about recurrence type is pending. Until steered,
implement fixed intervals in minutes/hours/days; calendar/DST rules are separate.

## Shared execution and persistence

Reuse MaiChat/MaiChatTools/MaiSessionSchedule.{h,cpp} and its four tool adapters.
Keep one-shot defaults and existing SQLite rows valid. Add an optional fixed
interval (zero means one-shot; positive intervals at least60 seconds, at most
366 days). Append typed fields/arguments compatibly and migrate additively.
Expose repeat_interval_seconds in model create/update/list results, translating
to typed milliseconds only after strict bounded integer validation. Changes and
cancel remain revision/session scoped and keep existing approval behavior.

Each recurring occurrence uses the ordinary existing MaiSendPrompt runner. At
finish, persist last success/failure information and transactionally advance to
the first anchored due time strictly after finish time; no overlap or duration
drift, and no burst replay. Busy sessions retain the existing deferred submission
behavior. Ordinary execution failure may be recorded while the next occurrence
remains scheduled. A cancellation prevents later occurrences according to the
existing scheduled-only cancel contract; do not silently turn it into interruption
of a running Agent turn. Explicit interruption of a current turn remains the
normal session control, with its existing result/approval semantics.

Retain one-shot24-hour missed handling. A periodic task missed by more than24
hours advances past missed occurrences without executing a backlog. Within that
window, at most one catch-up occurrence executes, then advancement skips to a
future anchored time. Startup's uncertain-started state remains uncertain and
does not blindly replay a possibly submitted occurrence. Preserve per-session
active limits, origin-key idempotency, revision checks, persisted-before-visible
ordering and integer/clock overflow checks. No background server, OS wake alarm,
new execution engine or replacement model catalog is introduced.

## Visible management and owner routing

Add a creation-center task-management entry, with actual title, instruction,
next execution time, interval, task state and latest result/error information.
Use ordinary controller/native APIs over the same store, never execute model
tools to populate a UI. Support create/edit/cancel according to existing task
state/revision rules; do not promise pause/resume or a full run-history database.
UI failures retain drafts and show real errors. The visible entry works from an
active conversation, independent of welcome cards or model initiative.

Root defines bounded management payloads in the existing owner SessionSync command
flow, reusing its account/device/login/session binding. Remote views must address
the owner device rather than inspect another device's local store. Desktop,
Android and iOS native APIs project this same contract. Ordinary/model entrypoints
reuse the same scheduler and credential/permission rules.

Clearly state: the owner device's MaiChat must remain running, awake and online;
mobile suspension/force-quit or a closed App does not provide guaranteed execution.
No live user task, account, device install or paid request is used for verification.

## Verification and separate ownership

Core scheduling writer owns only shared schedule header/implementation/tool adapter
and the existing MaiSessionScheduleTest.cpp. Root owns host/native/remote/desktop/
Android UI integration and docs; Mac may own iOS management view only after the
ordinary API contract is supplied. Current card styles remain a separate change.

Verify old database migration, zero interval compatibility, create/update bounds,
origin idempotency, bounded anchored advancement, failure continuation, busy/no
overlap, missed intervals, cancellation, uncertain startup, session isolation,
revision races and overflow. Use fake time and owned fake submits; no live tasks.
Run the existing normal schedule/controller/owner routing/native tests plus
appropriate UI checks and required Core suites. Bind exact source and normal
consumers, and report actual platform/runtime limits.
