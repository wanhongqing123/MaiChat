# Model failure notice disappears during desktop history replay

## Reproduction and expectation

The user reports no visible error after sending with gpt-6.1-sol and describes the provider balance as exhausted. A request failure must be visible in its own conversation, and reloading that failed conversation must preserve the recorded reason without submitting another request.

## Observed boundaries

The running Mac process is the installed4.0.2 App. Current AppLog has no matching HTTP/provider error metadata, so the original request status/code and the screenshot cause remain unknown. The initial passive investigation did not send a provider request or read user databases.

A private helper linked to the normal final4.0.3 App libraries returned synthetic Network and RateLimited failures without any model text. Immediate notices, repeated errors and cached session switching worked. A newly constructed Panel replaying the same session lost the error. This is an independently reproduced UI defect, not proof of the screenshot's cause.

## Narrow change

Use the existing latest MaiTurnOutcome Failed.error to restore one stable error notice on a cold page. Live SessionError detail remains authoritative before outcome persistence. Running/queued new turns and terminal success/interruption suppress previous failure notices. The UI patch changes no Core, storage format or provider retry behavior and does not submit another request or replace an installed App.

## Verification

Mac normal App and component builds passed. The original product plus the new unchanged test TU produced4 failed rows (fresh Panel and owned store reopen, Network/RateLimited), each missing the expected recorded error. The patched product passed10 Qt test cases including those4 rows,2 success/interruption and early-live-event cases, and the existing cross-session and context-budget error tests. Repeated open showed one notice. A private-profile normal App smoke passed. The owned cold-replay screenshot was visually inspected.

The early-live-event case injects a SessionError into the Controller/UI boundary while a synthetic second model call remains blocked and its persisted outcome is Running. It is a UI-ordering fixture, not a real HTTP capture. Root independently tested real localhost HTTP429 insufficient_quota with model gpt-6.1-sol: one request, one SessionError, no committed response text, nonempty detail. After explicit user authorization, one separate native Responses probe returned a nonempty Protocol error. Its private response/credential-route metadata is retained outside the repository; it does not reconstruct the original process credential/proxy snapshot or the screenshot request. No second provider call was made.

Installed4.0.2 and original4.0.3 Release assets were not replaced, restarted or repackaged. This is a reviewable UI candidate, not a deployed fix. The source is an overlay of the three bound UI/test inputs on the unchanged validated product tree.


## v2 review correction

A valid Failed outcome may carry an empty error message. The first UI candidate displayed the live generic failure but removed it at Idle/replay. Two new rows proved this regression on the first candidate (2 failures); the same rows passed after adding the identical generic failure fallback for recorded errors. No quota/balance classification is inferred from a code or empty message.

The final normal Mac component passed14 cases with0 failures: Network, RateLimited and the separately observed Protocol class, Panel/store reopen, empty-message live-to-idle/cold fallback, active/success/interruption, early-live-event ordering, repeated open, session isolation and the existing context-budget error case. Normal App build and private-profile smoke passed. The original product RED, candidate-v1 empty-message RED, v1/v2 intermediate passes and native one-off probe remain separate evidence. The original installed user App remains untouched; no new installer or release was produced.
