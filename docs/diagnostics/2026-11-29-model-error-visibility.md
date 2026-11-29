# Desktop model failure visibility, 2026-11-29

## Reproduction and expected behavior

Report: sending with gpt-6.1-sol after the reported balance exhaustion showed no error. A failed request must show its recorded reason in the same conversation. Reconstructing the page or reopening the session store must preserve that reason without submitting another model request. Starting a new turn, completing it or interrupting it must clear the previous failure notice; another session must not inherit it.

The later requested input acknowledgement is documented in [error-dismiss-on-input](2026-11-29-error-dismiss-on-input.md): accepted new text hides that turn's error within the same Panel, including later page restoration, while leaving the persisted outcome unchanged. The initial visibility investigation below predates that follow-up rule.

The investigation and UI change start from main 8eb09fbffaf5e37a8c9ae542c4a8bdbf05e1078a (the same product inputs as released 4.0.3 source 2b02dfe0). The currently running user Mac App was independently identified as installed 4.0.2, PID64161, started Nov28 02:31, executable SHA256 0e6b30cbe9771081776034ae0c2e387430a508cc11c181e5a09f7b27136a7d33. It was not stopped or replaced. A safe scan of the current AppLog found no matching HTTP/provider error metadata. The original screenshot request and whether its page was reconstructed remain unconfirmed.

## Transport and event evidence

Responses HTTP parsing, retry policy and Controller failure forwarding have no functional change between 4.0.2 and the released 4.0.3 inputs. Upgrading alone was therefore not treated as a proven fix.

Root ran the existing Windows stream-recovery test successfully, then an owned copy of the same normal-Core consumer with model gpt-6.1-sol and a local HTTP429 insufficient_quota response. It observed one request, one SessionError, no committed response text and nonempty detail containing the synthetic status/message/code. This is localhost evidence, not a real provider response. The diagnostic registration was removed from the private CMake input afterward; production Core was unchanged.

After the user separately authorized a real test, Mac exclusively consumed one native Responses stream with no tools or retries and a minimal synthetic input. It returned a nonempty no-credits denial, classified by the existing enum as Protocol (7). The ordinary interface exposed neither original HTTP status nor raw provider code/type, so these remain unknown; no429 is inferred. Output text and tool callback counts were zero. No second request was made. The private receipt and credential-route details stay outside the public repository. The original running process credential/environment snapshot was not compared, so this does not reconstruct the screenshot request.

## Independently reproduced UI defect and narrow fix

Owned production-component tests showed live errors and cached session switching already worked. Rebuilding the Panel or reopening an owned SQLite session store lost the latest failure because the error was only a transient page notice. Windows independently reproduced all four original Network/RateLimited cold-replay failures (2 initialization/cleanup passes, 4 failures).

AgentChatPanel now restores the existing latest Failed turn outcome into one page-local stable error item. SessionError is emitted before finishOutcome, so the live signal detail remains authoritative rather than rereading a potentially older or Running outcome. Recorded errors with an empty message use the same generic failure fallback as live errors. Active/queued turns, Completed/Interrupted outcomes and unavailable old metadata do not restore a previous failure. There is no Core, database, transport, error classification or retry change.

## Review and verification boundaries

The first candidate's empty-message fallback was insufficient: live generic text disappeared at idle/cold replay. Mac recorded two failing rows against that candidate, then fixed the same persisted-message fallback. Final review found no remaining material issues. The final Mac normal component passed14 cases, including Network/RateLimited/Protocol page and store reopen, empty-message live/idle/cold fallback, early live-error ordering while the stored outcome is Running, subsequent success/interruption, repeated open, session isolation and the existing context-budget error case. The normal Mac App build and private-profile smoke passed. Root verified all27 packet manifest entries and exact baseline source bytes, and inspected the owned final screenshot: the generic failure is visible once.

Mac binary hashes in the supplied receipt are collaborator declarations; the binaries were not supplied for independent Root rehashing. This task has not replaced the installed user App, changed a release asset or replayed a user prompt. Mobile UI is outside this desktop-only change.

## Final Windows verification

Platform: Windows11, MSVC2022, Qt6.12.0, native windows QPA. The private normal consumer uses the unchanged released product inputs with only the three final UI/test overlays. Final LF SHA256 values:

- AgentChatPanel.cpp: e91d626a15e184483c03278c64f150065d285ecd100976dc9c87ebab9ede4bd4
- AgentChatPanel.h: aa6ed9e29788d02fbebe6547ae0441745414f8d25af2aef93d51d05836513e4d
- AgentPanelSessionTest.cpp: 2104e0c51f85afcb006535e00e29f08aa3866d816e9df16f131f47966ea61ada

With the final unchanged test TU and original product, normal configure/build succeeded and all8 regression rows failed as expected: six nonempty Network/RateLimited/Protocol cold-replay notices were missing; two empty-message rows lacked the live fallback. The original-product test executable (SHA256255a1901b1abbb3b0771efe12578065fe2be6e44a2f8780fd76d5daa885ba399) and logs are retained privately. An earlier build-launcher timeout occurred before tests and is preparation evidence, not a behavioral RED.

With the final product overlay, normal configure completed in34.125s, normal App/component build in46.054s, and the official run-tests-windows.ps1 wrapper passed14 cases,0 failures (QtTest7467ms). The test executable SHA256 is a90cef54793b7d411a1ec0c1d033b3be496b94c285e4a2e6a11d1835f353c21f. Root inspected the actual owned screenshot and saw one generic red failure notice after cold replay. No provider request was involved in these tests.

The normal App build completed windeployqt and PE verification. A private staging directory and actual private ZIP extraction each passed the existing runtime verifier (3 binaries/116 imports) and clean-System32-PATH smoke with separate owned profiles, exact child image path/PID and executable hash. Both ran the same candidate App SHA256 c6a2be2d9828257f4674f0bb9dff21e17d726186fb767019a728ea6e3fd8b437. The candidate still carries the baseline4.0.3 version; it is not a published4.0.3 replacement. No setup installer, installation or release operation was performed. Staging preparation initially rejected missing CRT/ImSDK locations in bin, then used the actual MSVC redist and normal desktop vendor input; those preparation stops are retained, not treated as App failures.

Evidence and safe binding receipts remain under .cache/quota-error-20261129, including final source hashes, RED/GREEN logs, owned screenshots and both smoke receipts. Private API receipts, probe source and credential-route metadata are excluded from this commit.
