# Desktop typed model-reconnection activity

The urgent desktop change consumes Core's existing ModelRequestRetrying event
with typed modelRetry fields from b22e4038. The previous UI exposed only the final
SessionError, so a recoverable connection wait looked like ordinary thinking and
eventual failure. No second retry loop or resend of a user message is introduced.

Controller forwards session/turn, attempt, limit, delayMs and waitingForConnection
on its GUI thread. It validates the currently active turn and clears completed,
failed, stopped, deleted and replaced-owner progress. Diagnostic lines contain
anonymous owner/turn tags and numeric progress only. They contain no prompts,
headers or credentials. ThinkingLine displays finite reconnection or continuous
network waiting; the latter never displays an invented1/0 budget. Busy, Stop and
the editable draft remain available, and returning to an active owner restores
its own progress.

## Verification and clean port

2026-12-08, Windows11 / Qt6.12.0 / MSVC14.44, native windows QPA, owned in-process
model and counter-tool fixtures. The test first proves that real Core emitted
typed progress before checking the host bridge. It also replaces the detail
string with opaque text to prove the UI does not parse English as numeric truth.

- Original host:8 results,2 passed/6 failed, missing bridge and empty activity.
- First combined candidate:5 passed/3 failed. A late tool projection could clear
  the activity; reprojecting the current typed status at that callback's exit
  fixed the observed ordering. The same eight assertions then passed.
- To avoid shipping unfinished history/directory work, a separate six-file clean
  port was generated against997a18d65. It contains only four UI sources, one
  registered target and its test. Baseline synchronous history remains unchanged.
  The test uses ordinary GUI queued delivery rather than the uncommitted history
  worker API. This independent port was freshly compiled and ran **8/0/0**
  (QtTest8.611seconds; wrapper9.724seconds), EXE SHA-256
  `579a7ae00e772fd36f1307912ff6f8dc6558724aec9b0d3053abd7500a9a82f0`.

The eight results cover actual Core-to-GUI delivery, success/final failure/cancel/
connection-wait data rows, and owner switching plus old-turn rejection. They
assert one original user message and one completed tool execution, GUI heartbeat,
Stop/draft availability and terminal cleanup. Real QScreen captures for all four
data rows were saved; finite and continuous-wait images were inspected. These
are owned widget results, not a claim that a user's installed App was updated.

The consumer's four sources and test were saved before the clean-port build and
restored byte-for-byte afterward, with fresh mtimes for a correct later rebuild.
Root's larger working-tree WIP was never replaced. Adjacent Core timing/Skill
test work remains outside this UI commit; the clean UI uses the public typed
Core API already committed in b22, not an unfinished history API.

Evidence is `.cache/core-stream-failure-20261208/clean-retry-ui/`: baseline/
candidate sources, manifest, patch SHA, patch-check, build/results, captures and
validation/restoration receipt. Earlier failed builds/assertions remain beside
that directory. Normal OFF/OFF product packaging, Mac no-GUI checks and the
final installed process identity are separate delivery steps. Existing public
5.0.6 assets and running user Apps were not changed by this validation.
