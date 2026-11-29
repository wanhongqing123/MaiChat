# Tool description delivery and context footprint

## Request and data flow

The user asks whether std::string description() reaches the model and requests
another shortening pass against actual Codex. The baseline is
5840ae01700ef7c204c75b0cd65d0d768c3640ec, with Core tree
d37ceb09779efe47af5b2adbc2d6e4e916680514.

MaiTool::specForModel normally copies description()/parametersSchema() into the
spec. Registry metadata uses the getter for discovery. The catalog selects and
freezes declarations by session/model, and MaiResponsesClient serializes the
loaded spec into tools[].description. Overrides matter: OpenAI apply_patch
already uses a108-byte native FREEFORM description and578-byte grammar; changing
its551-byte ordinary getter does not change that OpenAI heading. Provider web
adapters can delegate to provider-specific specs.

Codex evidence uses distinct local revisions: Windows
8b2c84ddccafe40dc0dc09f9f52bcbdc9dc45d66 and Mac
af71942309704997f4bdc86c020717646423c080. Simple shell/write/image/patch headings
are short, while platform safety and complex permission/lifecycle descriptions
can remain longer. This product does not copy MCP discovery or PTY-always claims.

## Narrow implementation and guide reachability

Nineteen long headings in17 Core/host C++ files were manually shortened. Critical
contracts remain: current observations and coordinate mapping, owned input,
secure manual entry, original-byte and capture completeness, preview cleanup,
partial file mutation, verified portraits/typed Active assets and paid approval.
Seedance2.5 remains disabled; no blanket video pause is invented. Names,
registration, Schema, grammars, parser/execution and approval behavior do not
change. A source guard proves all17 production files byte-identical outside the
selected getter bodies; MaiTool.h changes only explanatory comments.

Complete terminal/history, mobile file commands, patch/storage, curl/browser,
computer/input and Ark/local-model workflows now live in the existing five
compiled builtin guides. Their names/frontmatter stay unchanged, no user Skill
directory is written, and all source bodies remain below16KiB. Group -h stays
a short directory, not an invented full manual or universal CLI help path.

New real manager/skill_read assertions produced25 missing-reference failures
against the old guides. After guide changes the same test passed. This checks
actual compiled resource/tool reachability rather than source presence alone.
Lexical discovery words such as compression/search/minimize/restore/verify stay
available; no generic hard truncation was introduced.

## Actual normal-Core and wire measurements

The owned baseline/post consumers link the actual normal Core archive and only
call registration, metadata and model specs. The default registry contains44
tools; it lacks App-only callbacks and has only6 of the8 bootstrap names
(skill_read/tool_search are host registrations). These are not full-App counts.
The102 source getter definitions include alternatives, not102 runtime tools.

| Scope | Before bytes | After bytes |
| --- | ---: | ---: |
|44 ordinary descriptions |14601|10244|
| Sol model-spec descriptions |14158|10102|
| GLM model-spec descriptions |14601|10244|
| Six present bootstrap ordinary descriptions |4496|2085|
| Six present bootstrap Sol descriptions |4053|1943|
| Raw/normalized parameter Schema |10643|10643|
| Sol native input grammar |578|578|

The same unchanged normal Responses serializer then made four owned127.0.0.1
POSTs: Sol/GLM before/after, fixed dummy messages/credentials, explicit direct
proxy, retries disabled and a permanent owned400 response. No tool execution,
specialist credential query or external provider request occurred. Before specs
come from the actual baseline consumer, after specs from the actual new archive.

| Captured serialized request | Before bytes | After bytes |
| --- | ---: | ---: |
| Sol complete body |28823|24760|
| Sol tools array |28548|24485|
| GLM complete body |28714|24339|
| GLM tools array |28485|24110|

Every non-description wire field, name/order, raw and normalized Schema and
grammar matches byte-for-byte. The ordinary description sample saves4357 bytes;
this is not a paid-token measurement or a claim about every App request.

## Windows verification

Normal App/Core and selected test build passed in489.493s, with14/14 existing
Core/host-mock suites passing (107.34s CTest). Coverage includes catalog/discovery,
help/Skills, native/mobile shell, output reread, patch, Responses protocol, runtime
and computer coordinate/held-input contracts. Relevant additional standalone-only
test sources are not wired into this normal desktop catalog and were not claimed
as executed; execution/Schema code for those tools is unchanged by the source guard.

Normal App deployment/PE verification passed (3 images/116 imports). A private
runtime staging copy with System32-only PATH and a fresh profile passed smoke,
binding PID35928 and App SHA256
e6b55307ea2dbe3fd322fc7222890362450a460bc0570404c4cd913be8763c72.
This is a source-only candidate, not a replacement of the published4.0.4 package.

The owned budget fixture was separately run verbosely to retain measurements,
with no changes to its guards or assertions:

| Window/reserve/base bytes | Requests | Sampled maximum | Hard input budget | Result |
| --- | ---: | ---: | ---: | --- |
|4096/128/0|3|3037|3891|Completed|
|4096/512/550|3|3221|3584|Completed|
|8192/512/550|4|4195|7680|Completed|

These are owned GLM-model/estimator fixtures, not provider billing or a guarantee
that arbitrary4k workflows fit. No summarization occurred. Existing v5 tool and
summary-v1 snapshots remain frozen; new scopes/unloaded additions see the new
text, while already loaded declarations may retain their older descriptions.

## Artifact and deployment boundaries

Baseline archive SHA256 is
293b9ce0b22e2053af0581dae13011c3ad31f19db80c1e343a013909980b2f27;
post archive SHA256 is
002801abef6e3485a48662537544088c6ede2dbebd2647201b9546c0e03b4f77.
Forty normal link inputs were fingerprinted and unchanged across each audit.
Source/body receipts, original requests, RED/GREEN, tests and budget observations
are private under .cache/tool-description-refine-20261129. Preparation-only
patch/encoding errors were corrected before acceptance and are not product REDs.

No installed App/device, public Release, backend
or live model-provider window is opened by this source-only change. The completed
iOS238 update remains pinned to its own fb0f source. No skill_create tool or new
execution core was added in response to the separate factual question.

## Mac consumers and the pre-existing Sky fixture mismatch

The exact description source is b97af047740014a73d0b57231353f7bda3c871a7
(Core tree15fc6cc8c4eb2269aed80802ab4fc3aacd8b47d3, MaiChat tree
d360c08cb25e04714d754da7a59979f392c5ac73). Mac normal App plus14 test
targets built in79.923s. Private-profile App smoke exited0 in2.569s. The
existing iOS Simulator27.1/min16.0 maichat_mobile consumer compiled in53.666s;
this was compilation only, without signing, installation or device execution.
The five guide bodies were found byte-for-byte in actual Mac App/Core/SkillTests
and iOS Simulator Core, and the real skill_read tests passed.

The first Mac CTest run passed13/14 suites. desktop_computer_sky alone failed
13 CHECKs. Its preserved original binary SHA256 is
72f6ff2b496b63b99c7830ccdf92847e0675713dd75cb5b4e7fcfc0a2a5bbc47;
original test source SHA256 is
b16b290cce1cb98ad32d7cba2e77686ec3cf0f21c9418cf7c6f1418db027e88d.
The original log and binary binding are retained, not replaced by later results.

The failing test attached x/y even to key/text actions and assumed that window
screenshots permit coordinate dispatch on every platform. DesktopComputerTools
publishes verified window-image/native alignment only under Q_OS_WIN. On Mac,
performSky correctly rejects coordinate actions from that unverified observation
before activation. Tools.cpp, Backend.h and the original Sky test are identical
before and after the description change; no description or execution regression
was inferred from this fixture mismatch.

The follow-up changes only DesktopComputerSkyTest.cpp. Windows keeps its exact
screenshot-coordinate dispatch assertions. Other platforms assert NotSupported
with no activation/input effects. Key/text positive cases omit irrelevant x/y,
and the native-element positive case remains. The reentrant activation test uses
a native element so it actually reaches its replacement callback on both platforms.
The two-axis wheel transport test uses fresh native/text-only window state,
without claiming a screenshot transform is calibrated. Product guards are unchanged.
Canonical updated test SHA256 is
a520d4efa620c72ef87b86892129d811b55dc6a3121885bbfd18c4d872a2bf34.
Windows rebuilt this target normally in6.751s and passed the single official-wrapper
CTest (0.23s; wrapper1.072s). Mac rebuilt only this target in4.991s and passed
the single case in0.97s (CTest0.98s; wall1.038s), with actual binary SHA256
3892903acb442e739c91c2f468d344dcbae46f91bcd423a3f34971900dcbb71b.
The other13 suites, App smoke and iOS compilation were not repeated for a test-only
edit. These are13 original passes plus one targeted corrected-test pass, not a
rewritten original14/14 run. Root verified the58-entry evidence manifest,32 canonical
b97 Git inputs, exact updated test bytes and original logs. Mac binary hashes and
guide-byte observations are collaborator receipts; the large binaries were not
transferred for independent Root rehash.

Mac owned estimator observations were3 requests/max2964 for4096/128/0,
3/max3148 for4096/512/550 and4/max4135 for8192/512/550, all Completed.
These platform-specific measurements do not replace the Windows values above.
