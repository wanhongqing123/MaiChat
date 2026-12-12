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

## Final current-module Windows checks

The tracked CodexAgent module `2e90c3a7` was initialized/verified and the existing
Cargo cache reused under its new source path. The normal offline/locked Rust
Release rebuild completed in1963.2s. Its current Windows outputs are:

| Artifact | Bytes | SHA256 |
|---|---:|---|
| codex_maichat_agent.dll | 181282816 | 7a3352dc51adc71436ae020b574a40677dbb8b6a130cea437530bb153b258614 |
| maichat-codex-helper.exe | 23621632 | 06e135f68b94db7ece426ce9a4ce099013b291c6f237ab551210e2a749275bfc |

The no-Qt C++ component built with MSVC14.44 and passed its five controls
(CTest1/1) with only Windows/System32 on PATH. PE imports contain MSVC/UCRT and
Kernel32, no Qt/MaiAgent. The App cache has BUILD_TESTING=OFF, so the initial
request for its nonexistent `codex_agent_cpp_test` target failed. A tiny
standalone component build under the same output root ran the existing controls
without enabling all dependency test suites or adding a dependency.

Final App/source parent is `cc1c01becce312bafc961477110e2062831a9d4e`, module2e90.
Normal build/deployment passed; complete actual current-DLL/helper host17/0/0,
SourceView16/0/0 and protocol3/0 passed. Windows-QPA focused visual controls5/0
also passed using the final staged artifacts. Model/effort, approval, actual
tool output and reattached stream screenshots were inspected; these show owned
fixtures, not a real user's account or paid-provider GUI acceptance.

Final App is192,102,400B, SHA256
`468ea63822c635cc0afa81d0b3f85fe2308b66661939e7ecc6ab4c358e767ed8`.
Private ZIP `MaiChat-win64-v5.0.9-20261212-cc1c01bec.zip` is331,633,682B, SHA256
`47fb1fb08ff5c856f43719aea122b05f337ca2231f12bdb151858a2750feba7f`.
Staging/actual ZIP extraction/native source artifacts have matching hashes for
App, DLL, helper and all four Codex notice files. Both directories passed the
five-binary157-import/plugin check and isolated bare-PATH windows-QPA smoke0,
with zero visible smoke windows and no login restore. See the smoke report.

The final staging+ZIP, build cache and small raw evidence are retained for review.
After full inventories, only this task's older red/green/candidate staging and
verified duplicate ZIP extractions were removed (3,370,013,766 logical bytes).
`cleanup-inventories/` and `cleanup-accepted.json` record every removed file hash;
the accepted final ZIP/staging are unchanged. No user App or old release asset
was deleted. This is a private5.0.9 candidate, not a republished5.0.9 asset or
evidence that Android/iOS, Mac GUI or the later common-tool WIP is complete.
