# Recurring Session tasks and ordinary management

## Request and behavior

The user requested periodic repeated tasks and visible task information/management
in creation center. Fixed intervals are the stated initial assumption after an
optional interval/calendar question; no calendar/DST rule is silently promised.
Zero remains one-shot; positive intervals are whole seconds from60 to31622400.
The existing owner App must remain running, awake and online; no background server
or OS wake guarantee is added. Execution uses the Session's current model,
workspace and normal permission policy and may consume model quota.

Existing typed store/runner and four model tools remain one execution path.
Recurrence advances atomically to a future anchored slot after success/failure,
without overlap or duration drift. Busy defers without losing the prior receipt.
Within24h at most one catch-up occurrence runs; older recurring slots advance
without backlog. Startup leaves interrupted started rows uncertain rather than
replaying them. Expired per-row processing and submitted claims are bounded by
the poll limit; prior one-shot missed SQL remains unchanged.

Additive internal columns track current submission and immutable original create
fingerprints. The existing real OpenSSL SHA256 helper hashes versioned,
length-framed original inputs. Identical same-origin retries return the current
task after advancement or edits; different content rejects. No instruction/history
database or duplicate executor was introduced. Ordinary edit/cancel semantics
remain scheduled-only; cancel does not stop an active Agent turn.

## Ordinary API and visible surfaces

The shared adapter serves session_task_list/get/create/update/cancel over the
same store. List is summary-only/default10/max50 and dynamically bounded48KiB.
The underlying store displays at most200 rows; it does not delete older rows.
Get returns exact original instruction bytes in Base64 pages of at most4096,
fixed revision and complete/next_offset_bytes (zero on completion). UI only
decodes complete UTF-8 and never silently edits a partial instruction.

Desktop has a visible task button, local/remote ordinary management dialog and
background serialized storage/scheduler worker. Android has a conversation-bound
menu/dialog and worker/native operations. Neither uses model tools to read a UI
list. Caller contexts, deletion, account/device/login/session and business receipt
IDs are fenced; transport ACK alone cannot complete an operation. Same-ID retry
timeouts/errors carry an attempt identity. iOS management is a downstream phase;
its ordinary C ABI contract is present but its UI/native validation is not claimed
complete at this checkpoint.

Five actions use the existing generic authenticated SessionSync route. Read-only
service source inspection found no additional action allowlist or deployment
needed;64KiB payload/96KiB frame/owner envelope limits are unchanged. No production
server was queried or modified to verify that source-level conclusion.

## Tool catalog compatibility

Previously loaded same-name v5 schemas cannot refresh merely by searching them
again. Current code therefore uses model-tools-v6- through the existing upgrade
mechanism, recording recurring_session_task_schema once. Existing v5 base/appends,
mode-v1, summary-v1 and raw tool history remain untouched. Bounded scopes rediscover
tools from bootstrap; legacy scopes retain full-declaration behavior. This can
rebuild a Session/model declaration prefix/provider prompt cache once; it does
not automatically call a model or rewrite old requests.

The final guarded catalog test on normal v5 produced expected missing-v6 RED
(exit1, currentScope); identical test with normal v6 passed. The first new-test
attempt indexed missing old-schema fields after a failed nonfatal CHECK and
aborted; it was corrected in the test and retained as a preparation failure,
not presented as a product memory defect. Canonical LF test input is
811d5d86cf5f607edcbf2d3d5fe627ca5070170fadcbc56c7c8836dae42fbe9c.

## Observed verification so far

Normal first Windows App plus targets built0 in118.052s; schedule/Controller/
task-dialog tests3/3 passed. Subsequent normal build passed and twelve of thirteen
suites passed, including eight Core suites and remote detail. The full Host suite
exposed one new fixture no-op-save expectation and29 legacy fixture failures.
Explicit GBK QTest logs were captured through the official Windows wrapper.

Nine old fixture functions, byte-identical to2945bb6e, used the configured raw
database instead of the already-existing current selected index (.v16); one
schedule query similarly used the unselected sidecar path. The memory tail
fixture also enqueued steering then expected canceled sampling to emit more text,
contrary to existing e02fd902-era behavior. Fixture-only path/setup corrections
kept original assertions/timeouts, filled owned history via an actual borrowed
in-memory store during a tool boundary, verified the assistant remains outside
the latest page and sampling is uncanceled, then exercised legitimate replan/
question cancellation. No production storage or sampling logic changed for these
failures. Representative corrected slots passed; full Host subsequently passed
105 cases/zero failures/one intentionally skipped disposable-local-TLS case.

Independent review found two real pre-release UI issues. A240-byte valid title
could be truncated by a120-character Desktop editor, and an old Android task
attempt timer could consume a newer same-ID retry. A focused normal Desktop RED
was preserved before lifting the editor bound and validating byte size; its full
dialog suite then passed. Android deterministic old-fence reversal produced
expected stale-attempt failure; restored fixed source passed24 owner-routing and
seven dialog cases. Earlier Android selected86 checks (including the owned native
graphics probe) passed; byte/draft/no-op/owner behaviors are not inferred from
text matching alone.

Private evidence is under .cache/recurring-session-tasks-20261130. Formatting
raw CRLF versus canonical LF fingerprint differences, initial missing test output
and malformed test setup are distinguished from implementation REDs. Tests use
owned stores, fake clocks/models/transports; no live user task/provider request,
credential export, backend write, installed-user App or Release action occurs.
Final platform consumer receipts and remaining UI evidence are appended after
the exact reviewed source is frozen.

## Reviewed Windows/Android checkpoint

The independent review's two P2 triggers are closed by source inspection and
regressions. Desktop editor accepts every legal240-byte title, validates new
edits by UTF-8 bytes and omits unchanged title/body/time/interval fields. A title-
only edit preserves original CRLF bytes and an unchanged overdue due time is not
rewritten. Android late transport errors/timeouts compare their captured receipt
instance with the current attempt, while a valid same-ID business result still
settles the latest waiter. Its24 remote receipt and7 dialog cases passed in18s
after the actual unfenced branch produced the expected deterministic RED.

The final normal task dialog/scheduler check built0 in18.171s and passed2/2;
the local panel's five selected entry/session/context/provider/disclosure slots
passed. Full Host after fixture corrections was105pass/0fail/1skip in27.982s.
The other twelve suites of the earlier13-suite run remain their original observed
passes; no failed original run was rewritten as a clean full run. Native task
operations/iOS management consumers remain downstream checks, and are not claimed
to run merely from normal desktop or JVM tests.

Actual owned task list/editor PNGs were captured from the production Qt dialog
and viewed (including split-codepoint UTF-8 instruction loading). Android final
Java compilation is normal/offline. Tests use fake gateways, clocks and owned
stores; no existing device schedule, real task submission, model quota or backend
was used to obtain these results. User Apps and public Release assets stay intact.

The final App-only normal build completed with exit0 in16.518s after the last
UI text changes. Its actual executable is190974464B, SHA256
1c1e400db820a11f0952ad6fe047f59fd8558f7b7fba7f069b9595a78f0118d2.
All six complete canonical built-in Skill texts occur in that binary. A fresh
owned staging/profile smoke completed with exit0, actual PID73084 and its exact
image path/hash checked, with PATH limited to Windows System32 and package-local
Qt modules. Login/account restore was skipped. This is a private normal consumer
with source overlays, not a new public package or installed-user App acceptance.
Thirty-seven changed product/build/test inputs were recorded; Windows-consuming
inputs match the normal lane by canonical LF bytes, while Android uses the main
source directly. Raw CRLF hashes are not conflated with Git blob hashes.

## Historical iOS continuation checkpoint

Checkpoint4c051ba27c984ec9473e542b8a11a796798f051a is pushed; its37 recorded
product inputs match the committed Git blobs. The ordinary iOS task sheet and
owner command integration are still pending. A focused XCTest entry case is
prepared using the existing owned tool-order conversation and app-bars launch
flag, with no live model/bootstrap operation. It requires a visible, hittable
ordinary entry, runtime notice, explicit unavailable-backend error, and closing
without losing the original transcript. This case has not run on Windows and
must not be reported as RED/GREEN before a Mac consumer actually executes it.

Read-only integration inspection identified an important adapter prerequisite:
AIBackend.requestAgentData currently adds force to ordinary operations except
tool_detail and im_session_binding. The strict session_task_* C ABI forwards
unknown fields to the shared allowlist, so the new Swift task bridge must omit
force as well. Existing string-only request/AIResponse projections also cannot
substitute for the typed task JSON and byte-page receipts. This is an integration
requirement, not an observed failure of a finished iOS task UI.

## Final iOS ordinary management consumer

The iOS implementation now uses the ordinary typed C ABI on its backend actor,
with the five task actions excluded from the common implicit force field. A
captured account/session/local-or-remote owner and selection/submission generation
bind the sheet. Remote management uses the authenticated owner command path and
waits for typed business receipts; ACK alone cannot finish it. Attempt tokens
fence stale timeout/send failures while a matching same-ID business result can
settle a retry. Owned transport self-checks replace only the authenticated I/O/ACK
boundary, not the production pending/receipt handlers or owner native store.
No real account/server cross-device transport test is claimed.

The visible clock entry opens an ordinary task sheet with summaries, next time,
status and latest result. Full instruction pages are joined as original Data
before strict UTF-8 decoding. Editor saves omit unchanged fields, preserve CRLF
bytes and unchanged overdue time, and retain drafts/retry identity on failure.
Equal/newer duplicate task summaries update existing paged rows instead of
discarding a newly observed revision. Cancel has an explicit borderless style:
the default List row action previously also opened details when cancel was hit.

Normal Mac/iOS observations retained in the final safe proof:

- Native MaiMobileAgentTests task-only build0/23.231s and actual owned iOS26.5
  Simulator arm64 execution0/0.708s.
- Normal old App plus final entry test build0/50.277s; actual missing-entry
  assertion RED65/29.336s, followed by ordinary entry GREEN.
- Eight ordinary Foundation contract tests passed, zero failures,1.743s.
- Independent cancel case, with no editor visible before the tap, RED11.355s;
  only the cancel button style changed, then the same case GREEN11.831s.
- Full ordinary native create-hourly/edit-title/retain-interval/cancel/result-row
  and owner receipt checks GREEN37.829s, normal build0/22.264s. Close preserves
  the original conversation transcript. A separate exit0/40.835s replay was for
  retained video review, not replacement of earlier observations.

Preparation failures remain separate. Synthetic Envelope.id initially used a
UUID string instead of the actual Int protocol; the fixture was corrected without
changing business assertions. XCTest taps initially hit a whole-row switch label
or an offscreen point, leaving the actual toggle off and creating a genuine
one-shot task. The driver now scrolls the containing Form, checks visible bounds
and unchanged instruction, verifies switch0-to1 and the interval field, then
retains the original hourly/canceled-state assertions. No Core interval behavior
was changed to turn these preparation failures green.

Final source is base866a7e9bfaf2532026c102dc44a6873c08c39252 plus twelve verified
iOS inputs (nine Task and three separately documented popup inputs). Root checked
the source-only package497754B/SHA256
12d193cadab2a326b64f56680040e209f87dacd76568be1ad44a2aa08224ab93,
all17 members and six Git-before blobs. The runtime safe-proof package548180B,
SHA256 c6a1dc51dc565de3ad2a385cf015af89a63628b54e0f1b5ee0a4fd2d3996ffad,
has49 rehashed members; all twelve final canonical source inputs match Root's
working source. Core tree b3163b38d28a8b8f9780135644cee959a41b839c is unchanged
by the iOS continuation.

The final normal unsigned arm64 Simulator Release built/linked0/130.500s,
SDK27.1/minimum16. It was not installed, signed for delivery or launched. Mac
records its executable SHA256
b7c29ca4a5f17fb288f6f24dd1fb20a3693aaf1c06a89b453e4047ff6038b093.
Mac checked all six complete Skill source byte sequences in the actual Debug
dylib, Release executable and C++ archive. Root checked those eighteen reported
fingerprints against its source, including builtin-agent7066B/SHA5fb2c1fd…;
large binaries/video were not attached, so Root does not claim independent binary
rehashing. Task replay had the same nine Task inputs with earlier Chat DEBUG
probes; final probe-free Chat had its own same-case run and final Release build.

Mac watched retained workflow frames and terminal stills. Root viewed the three
received list/editor/canceled image-channel PNGs. Their1290x2796 dimensions and
visible content were checked, but received raw bytes differ from the original
PNG fingerprints in the external visual manifest; no raw equality or cause of
the difference is asserted. Mac retains the original PNGs/video privately.

The existing owned custom Simulator was shut down successfully. Default device
set plist hashes before/after match. No user App/iPhone installation, live user
schedule, provider/model/backend request, SDK download, signing/profile change,
Release upload or publish occurred. Windows/Android earlier checks retain their
original platform bounds; Android physical/emulator and iOS real-device behavior
for this new feature are not inferred from JVM, Simulator or compile results.
