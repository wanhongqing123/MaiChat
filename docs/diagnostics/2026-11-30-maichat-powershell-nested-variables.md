# PowerShell pipeline variables lost in a nested command

## Reproduction and expected result

On 2026-11-30 the user supplied a Windows MaiChat exec_command failure: a command
starting powershell -NoProfile -Command followed by a double-quoted pipeline used
$_ in Where-Object and computed Select-Object properties. The child parser saw
.DriveType/.Size/.FreeSpace without $_ and failed with MissingEndParenthesisInMethodCall.
The expected operation is to preserve the pipeline object and calculate disk
size/free/usage values. The original installed App version/process was not
inspected, and the user's disk/file command was not executed.

Base source is 4c051ba27c984ec9473e542b8a11a796798f051a. A focused new case in
MaiUnifiedExecToolTests executes the real registered exec_command and production
MaiShellSessionManager with a fresh owned workspace and login=false. Synthetic
PSCustomObject fields replace disk and file reads: DriveType3, Size2GiB and
FreeSpace1GiB. The exact $_ pipeline/computed-property structure remains, and
successful output must decode to TotalGB2, FreeGB1 and UsedPct50.

## Decisive observations

The focused normal target built with exit 0 in 4.734s and the official Windows
wrapper case completed with exit 0 in 3.478s. Its assertions verify four forms:

1. Direct PowerShell pipeline in cmd with default interpreter: success and all
   three computed values correct.
2. The same pipeline wrapped in powershell -NoProfile -Command "..." under the
   default interpreter: nonzero exit and the observed .Size/1GB parser context.
3. The same wrapped text with explicit shell=cmd: success and all values correct.
4. Explicit PowerShell child whose script is protected by an outer literal
   single-quoted argument, with doubled embedded single quotes: success.

The local default resolver selects PowerShell before cmd. The manager builds
native PowerShell argv and calls CreateProcessW with the resolved application;
its cmd quoting branch only applies when Cmd was actually selected. Thus the
controlled default path has an outer PowerShell evaluating the double-quoted
child script. That expansion consumes $_ before the child parses it. cmd itself
does not explain the variable loss in this reproduced structure.

The comparison with Codex is recorded separately in
2026-11-30-codex-powershell-variable-boundaries.md, with installed-binary and local
checkout provenance distinguished. Both products can encounter nested-shell
quoting mistakes even when ordinary PowerShell argv transfer is intact.

## Narrow correction and limits

Desktop model base instructions now explain that cmd means script text rather
than cmd.exe, Windows already selects PowerShell when available, and pipelines
should be submitted directly. They explain the outer double-quote expansion and
direct the model to the existing shell selector or a script file when a child
interpreter is required. The same explanation is available through the existing
builtin-agent Skill read path. No tool schema, cached catalog prefix, launch
semantics, approval identity, command string or user command is rewritten.

Consequently a caller that deliberately submits the original ambiguous nested
text still gets PowerShell's native error; the regression retains that assertion.
The correction improves the model-visible execution contract rather than
silently guessing a replacement command. No real model call was used to claim
that every future generated command will follow the guidance. Existing frozen
tool declarations/history remain untouched. Current installed Apps require a
later rebuild/update to consume the changed instructions.

Private evidence is under.cache/maichat-powershell-variables-20261130, including
the normal reproduction and final consumer logs. No live provider, backend,
installation, user database or disk/file contents were used or changed.

## Normal consumer verification

The normal Windows App and relevant targets built with exit 0 in 86.599s.
All nine Core/shell suites passed in 108.41s through the official Windows
wrapper, including the four new interpreter-boundary forms, existing real
process/approval/cancellation cases and Skill/discovery/protocol/runtime suites.
The normal Controller host-registration/model-request case also passed; it uses
an owned scripted model, not a live provider.

A first private artifact assertion detected CRLF bytes in the newly edited
guide while checking canonical LF text. The guide input was normalized to Git's
LF bytes before the final resource/App rebuild, and the original artifact and
failure were retained separately. This is a build-input byte-binding correction,
not a claim that the passing original test run used different bytes.

Read-only local process metadata additionally found installed maichat.exe
PID27200 at D:/Program Files/MaiChat/maichat.exe, SHA256
cd295edb7aab7976974e978579b0e5a3eab50f379ff47c6d79bedbb52c9a295f.
Its version resource was absent. This process was not stopped, replaced or
assumed to be the origin of the quoted command. No user process command line
or content was inspected.

After LF normalization, the normal App/Skill targets rebuilt with exit 0 in
80.125s and both affected Skill suites passed in 5.66s. The final owned App is
190974976B, SHA256
4c17a87782f2bf73a07a14e415c422002d0296db718b6d34e988b32f9fdea2af.
Its binary contains the new model-instruction marker and all six complete LF
Skill source texts; the changed agent guide is 7066B. A fresh private-profile
smoke verified the exact image/hash and local Qt modules with System32-only
PATH, exiting 0 in 1.697s, actual PID31940. The earlier nine-suite result remains
the original run; the byte-only resource correction received its own affected
consumer checks rather than relabeling the older artifacts. Read-only independent
review found no blocker in the instruction/test/diagnostic change.
