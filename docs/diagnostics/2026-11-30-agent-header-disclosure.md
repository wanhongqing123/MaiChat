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

## Mac verification and terminal fixture readiness

Mac consumed exact58b8d3c6 and built normal App plus three UI targets in32.478s.
The two new slots and the other context/model/group/receipt checks passed. Its
first selected local run was13 passes/one failure: the existing cross-turn
terminal fixture received a valid running session capability with empty first
output after about1.014s, then immediately asserted a PID was already present.
No product contract promises first-yield bytes. This does not prove why startup
took longer in that original run; no non-timing cause was established.

Only the test fixture changed: bounded empty write_stdin polls on the same
capability collect readiness bytes, then the original VT/PID/liveness assertions
run on the combined stream. It does not restart the command, change production
timeouts or remove later same-task-ID/approval/write/cancel/receipt assertions.
The first group's count includes actual readiness polls. Canonical final TU
SHA256 is6fdc0cb68ade1eebe6c524fb2d142448eb4ebde3857c94d5097defd7a5ff7811.
Windows rebuilt the target in14.536s and the same slot passed (wrapper13.122s).
Mac rebuilt only that target in20.189s and its single slot passed in10.456s
(init/slot/cleanup3/0). Original failure logs, raw first result and binaries remain.

Mac's original independent remote detail CTest passed in5.506s, the two Sync
slots passed in3.173s and private App smoke passed in2.750s. These results were
not rerun for the test-only readiness edit. Root verified all40 members of the
1045172-byte safe archive SHA256
61dc41168ced064ba1a5dd469c08609b9e83bf37083414b829a43bb3a8ce63c9,
the14 canonical source bindings, original logs and updated TU. Large binaries
were not transferred; Mac artifact hashes remain sender-side observations.

## Follow-up: compact arrow spacing

The user then circled the gap between summary text and the new arrow. The final
shared widget aligns the summary button to its content instead of stretching it
to the detail column, reserving22px trailing padding for the existing large glyph.
Arrow size/click height and detail ownership stay unchanged. Padding-only8px and
content-aligned8px attempts are retained as superseded visual candidates; the
latter crowding of the final character was corrected before acceptance.
Final Group source SHA256 is
ac30e9bdbfe3deb71a6c7d3fad790b26ec5684d8f2862b2c3ca9026a10b9f40a.

Windows normal App/target rebuilt in17.891s and the arrow-click/group-category
slots passed. Actual final compact PNG was viewed. New private-stage smoke
exited0 in1.776s, PID43400, App SHA256
48408d5469565dc28a47619880f93efa0827bcf48f5b4a5342fed51ef6dd7ea9.
Mac rebuilt App/target in4.600s and the same two slots passed in3.887s; actual
compact PNG was viewed and matches the requested tighter spacing. Its actual
App SHA256 is05cdab2c2c7ff41e057c94b78fdf9ee0635c0116c7ef294b670ccbcf1277cdc4.
Root verified the12-member82720-byte safe archive SHA256
d3e173508d76016710afd91f73a451294a96b6d53b99e9d5d41b178f2ecdb203
and exact final widget/TU bytes. Mac's earlier independent checks remain separately
reported, not rewritten as a fresh full run on the compact build.

No installed user App, Release, provider request, real user data or old fullscreen/
media probe was changed by this desktop work. Source version remains4.0.4 and
published4.0.4 assets are unchanged. The later separately authorized mobile card
style work has its own isolated simulator and native-view verification records.
