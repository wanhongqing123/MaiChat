# Windows Codex runtime packaging, 2026-12-12

## Reproduction and scope

Normal Windows Release/OFFOFF consumption used product `561f09bb9`, doc-only
parent `31220821d`, and Rust fork `2a008e96b7a3610708ad43814b988051d0e97b5e`.
The reused build is `.cache/r311/build-msvc`, MSVC14.44/x64/Rust1.99.1,
offline/locked release with incremental disabled. The first build was interrupted
after1088.5s; its nonzero receipt remains. A direct Cargo resume with live file
logging completed in852.3s, then the normal App build/deployment finished in22.4s.

Actual Windows outputs:

| Artifact | Bytes | SHA256 |
|---|---:|---|
| codex_maichat_agent.dll | 181382144 | 4b0036fb98a8acce2cb11be5e8d8f1582e376f513fcbf7fd254687c4234f291a |
| maichat-codex-helper.exe | 23653376 | e8e0ec98016adf0a56e65ccbb8abdee10f0c2a1fc31859d8a7943739c4de73fd |

Before packaging changes, the actual copied DLL/helper passed the registered
Windows Qt host suite17/0/0, including owned local Responses requests, host-only
credentials/refresh, original approval/question/tool execution, model routing,
reattachment and destruction. No library/helper environment variable was omitted
to turn native checks into skips. Separate SourceView baseline was15/0/0;
portable protocol3/0 and source delivery/fence controls8/0 are distinct runs.

## Packaging RED and fix

Run the ordinary Windows packager against the completed build with a fresh
task-only `-OutDir` and `-SkipZip`. It exited0 and its original PE check passed,
yet staging lacked the Codex DLL, executor helper and all four generated Codex
license/inventory/notice files. The DLL is loaded through QLibrary and absent
from maichat.exe's import graph; windeployqt cannot discover it or the helper.
This was an actual staging-contract RED, not only a text audit of the script.

The packager now requires and copies both built artifacts with SHA comparison,
copies the four original notice files through the existing checked license
loop, and invokes runtime verification with `-RequireCodex`. The verifier
requires both artifacts in that mode, rejects an orphaned pair, and inspects
their PE imports alongside the App/ORT. Standalone validation of an older
package without Codex remains available when the switch is not supplied.

The same staging contract passed after the fix: six files present with exact
source hashes, five PE binaries /157 imports / Qt plugin checks passed. A
negative control temporarily moved only this task's staged helper, confirmed
verification rejected the missing dependency, then restored the identical
helper hash and passed verification again. Staging's actual DLL/helper also
passed the local-execution and routed-model-picker host controls4/0/0.

## Evidence and limits

Receipts are under `.cache/core-stream-failure-20261208/codex-win-*` and
`.cache/windows-codex-20261212/` (native resume, package red/green, missing-helper
negative and staged native controls). The private staging version is5.0.9;
no public asset/tag/release was replaced and no user App was installed/stopped.
Only owned temporary accounts/storage, mock suppliers and execution workspaces
were used; no paid request or real chat/clipboard was read.

These results precede the subsequent portable C++ adapter checkpoint647ec5307 /
CodexAgent2e90c3a7. They are not reused as acceptance of that changed C++ runtime.
That tracked module is consumed separately for fresh Windows checks. Its Rust
tree comparison has no changed production `.rs` file; Cargo.lock/export script
and an added test differ, and the1215 locked package name/version/source/checksum
identities match. This source comparison does not replace the new adapter's
actual build and lifecycle tests. GUI, bare-PATH staging/ZIP smoke and final
committed-source packaging receipts must be recorded separately.
