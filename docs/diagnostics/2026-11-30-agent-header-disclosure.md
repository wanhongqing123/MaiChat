# Provider header and larger tool disclosure

## Requested operation

The user's two annotated screenshots circle the small arrow following a shell
group summary and the context-use header. The requested behavior is a larger
disclosure arrow and the current model provider identified above context usage.
The separate bundled skill-creator request continues independently.

## Change and evidence

AgentChatPanel adds one centered single-line provider label above the existing
context row. It resolves the current session's effective model and reads the
existing exact cloud catalog: OpenAI, DeepSeek, GLM and OpenRouter are displayed
without prefix/credential guesses. Unknown session models say provider unconfirmed;
temporary host connection labels cannot replace an existing session's identity.
The model ID remains available in the tooltip. Context arithmetic and request,
approval, credentials and model selection code are unchanged. This provider
header applies to the local panel shown in the screenshot; no remote model
protocol or remote provider header was added.

AgentToolGroupWidget, shared by local and remote tool summaries, renders its
chevron as a separate22px label and reserves width/height for it. The label is
transparent to mouse events; the original summary button remains the click and
keyboard target. Summary text and receipts retain their original ownership.
Existing exact-text tests now independently check the title and chevron where
needed, rather than requiring the former tiny inline glyph.

The two new owned component slots failed against the original production UI:
the provider label and enlarged indicator did not exist. Their original test
logs and binary are retained privately. The first new candidate passed both
slots and model/context checks, but a retained group assertion still expected
the old inline glyph. That original mismatch is retained, and the assertion now
checks both visible elements and the existing expand/collapse behavior. Actual
PNG inspection also caught wrapping in the provider-only state; wordWrap is now
false and a regression assertion covers it.

Final normal Windows App plus local/remote test build exited0 in25.710s, including
normal runtime deployment/PE verification. Eight selected local panel slots passed
through run-tests-windows.ps1: provider/session identity, arrow click target,
actual context percentage, selected-session model, consecutive tool grouping,
group categories, command receipts and cross-turn exec receipt/session behavior.
The receipt slot includes its existing data rows. The complete remote_tool_detail
suite passed, plus the two SyncHost slots for remote group text/expansion/update
identity. No assertions, product guards or receipt execution paths were removed.

Actual production widgets with owned data were captured and viewed at normal
and narrow widths. The header remains centered with context values intact at
1100/780 logical pixels with video-circle action hidden/shown; the provider-only
case is one line and the larger arrow is visible. These are test fixture images,
not screenshots of an installed user conversation. No screenshot's unrelated
playback/seek diagnosis was treated as an instruction to change media behavior.

The normal Windows App SHA256 is
49b042a990d9e0a477a4156e5e1ec99c320e4ffccb35d4c95b8f8875f1feebf3.
Its private runtime copy passed smoke, PID61996, exit0 in1.906s, clean System32
PATH and fresh profile. All six final built-in Skill byte strings are present in
the actual App and normal Core, including the separate creator resource. Eight
Core suites also passed against the resource change; these are recorded in the
creator diagnostic rather than counted again as new UI tests.

Private normal source overlays, receipts, RED/candidate/final logs, actual binary
hashes and PNGs live under .cache/agent-header-disclosure-20261130. The official
wrapper's Qt -o output was separately copied before later slots could replace it;
the missing-label RED was rerun against the retained original UI binary for that
reason. This is an evidence-capture repeat, not an additional failure type.

## Remaining platform boundary

Mac final UI consumers await the exact committed source at this checkpoint.
Its already-passing creator-only App/three Core tests/iOS compile receipts are
not claimed to validate this later UI. No App installation, Release, provider
request, real user data or old fullscreen/media probe was performed. Version
remains4.0.4 in this source-only build; published4.0.4 assets are unchanged.
