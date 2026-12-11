# Creator / IM command-card presentation parity (Windows)

## Request and reproduction

On 2026-12-11 the user supplied paired Creator and ordinary IM screenshots and
reported that their command cards still differed. The visible differences were
Creator's `exec_command` metadata, raw command-input JSON, white field strips
inside the gray detail card, and wider timeline gutters. This is separate from
the earlier report of a large blank area after expanding a mixed IM tool run;
that earlier issue remains open and is recorded in
`2026-12-11-im-expanded-tool-gap-field-controls.md`.

Reproduction uses the current production `AgentChatPanel` / `RemoteAgentPanel`,
owned local memory messages and the normal remote history/detail callback.
Open a six-part command run, expand the run, then expand its actual member
`prt_owned_run_3`. Its input is an owned `printf OWNED_COMMAND` JSON document
with a requested work directory and `yield_time_ms`. No command is executed,
and no account, user conversation, clipboard or supplier is accessed.

Baseline root HEAD was `266460377a478c7f81794fcbbd3395c0a9b420fb`.
The reused Windows build consumer was at `ca8419d98fc88854615beaee1113a374d3aaaf7d`;
the relevant production UI files were identical to current main before this fix.
Validation receipts explicitly retain that consumer HEAD; the task product
overlays are separately inventoried, rather than calling an overlaid build an
exact clean checkout of that commit.

## Evidence and cause

The finalized unchanged eight-data-row control against original product files
reported **3 pass / 7 fail**, including Qt setup/cleanup. Remote readable input
was already a positive control. Both gutters were 48 rather than 28; both actual
host captures sampled white (`#ffffff`) instead of gray (`#f5f5f5`); local input
was raw JSON; both member labels were `exec_command · 已完成`.

* Both Creator hosts applied unqualified `background:#ffffff` CSS to their
  descendants. Field-section widgets therefore painted white over the common
  gray card surface.
* The local canonical field worker decoded input but did not use the existing
  `AgentToolDetailRow::parametersText` formatter already used by IM and remote
  Creator. Raw backend bytes and displayed text were already separate values.
* Typed card fallback titles and member metadata used raw protocol tool names,
  bypassing the common Shell-family classification used by group summaries.
* Creator themes and width calculations retained 48px gutters; IM used 28px.

Initial remote test attempts replaced the command handler after opening the
session, which correctly invalidated source bindings. Those failures are not
product evidence. The finalized fixture installs its ordinary handler before
opening and returns detail results on a later event, preserving real request,
message, part, call, revision and offset identities.

A transparent section grabbed in isolation also sampled palette white after
the product fix. The final pixel assertion captures the host and maps the actual
field coordinate using the pixmap device ratio, so ancestor paint is included.
Both original and fixed products were then tested with that same assertion.

## Change

Scope Creator host background CSS to the host. Share the IM 28px horizontal
timeline inset across IM and both Creator hosts and all their width calculations.
Use one display-name helper backed by the existing Shell-family classification;
preserve raw tool names and routing IDs. Local input formatting runs on its
existing canonical worker only after the final valid UTF-8 page, retaining raw
bytes, cursors, revision/owner gates and stored input/output unchanged.

The working-directory formatter remains factual: requested directories are
marked as requested unless execution returned the observed directory. No directory
is inferred from a `cd` command or from a session's unrelated metadata.

## Verification and retained failures

Evidence is under `.cache/tool-card-parity-field/` and the existing
`.cache/core-stream-failure-20261208/tool-parity-*.{json,log}` receipts.
The normal `maichat` build completed with deployment and PE dependency checks
(3 binaries / 116 imports and plugins). On the same product source:

* Native Windows Creator source-adapter group: **17/0**, including all eight
  parity rows and the original shared-row / six-real-part controls.
* Shared message-row group, offscreen: **62/0/1** original opt-in image skip.
* Ordinary IM native layout/history/tool group: **18/0**.
* Remote canonical detail group, offscreen: **47/0**; remote automatic history:
  **9/0**. These are separate targets and runs.
* Canonical local field worker / stale preview / warm audio controls: **7/0**
  after adapting the fixture to open the actual member after its outer run.
* Local cache/history, bounded collapsed details, five command-receipt data
  rows and the updated timeline width contract: **19/0**, offscreen, 24.487s.

The first local worker control had **3/4** because its old fixture opened only
the outer run, so no canonical read reached its owned barrier. The broader cache
selection first reported **12/7**: old single-level field assumptions and the
superseded 48px design expectation. Raw failures remain. Test updates retain
canonical paging, owner-switch/destruction, old-revision rejection, original
stored bytes, collapsed allocation and bounded field assertions; they perform
the current two-level user interaction instead of making outer expansion load
all fields.

Actual owned local/remote native captures were inspected: readable command,
Shell labels and continuous gray card interiors were visible. This is Windows
owned-fixture verification, not a claim of a new Mac build, installed user App
or end-user acceptance. No version, release asset, tag or normal user process
was changed. No message was sent to the Mac collaborator.

## Clean committed-source follow-up

Product commit: `89e04b676ad72554bdb2262214bd71faebaf51f1`. After consuming the
intervening Codex-only commits normally, the existing consumer was fast-forwarded
to this exact commit. Its only remaining pre-existing change is the Qt submodule
overlay; no product/test file overlay remains. Normal App plus all seven test
targets rebuilt successfully (`tool-parity-exact-r2-build.json`, 48.512s).
App EXE SHA256 is
`110965324fe116f7922e3e71d33bea358862e2c38aa887ca806ae6bed3bc0e98`.

On this exact committed source, the seven separate groups again reported
Creator **17/0**, Row **62/0/1**, remote details **47/0**, canonical local fields
**7/0**, local cache/receipts **19/0**, IM window **18/0** and remote automatic
history **9/0**. Actual local/remote native captures under `exact-shots/` were
inspected. `exact-final.json` checks each receipt's source commit, current test
binary SHA and raw totals, plus the protected unrelated Skill working-file SHA.

The first exact-consumption attempt was rejected by Git on a CRLF-only stale
index stat. Its subsequent baseline build is retained as
`tool-parity-exact-build.json` and is not used as exact-source acceptance.
Refreshing that one index stat allowed the normal fast-forward; the `exact-r2`
build and `tool-parity-exact-*` test receipts identify the actual committed source.
