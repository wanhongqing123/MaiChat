# Windows / Android 5.0.7 formal publication

Published 2026-12-09 21:19:52 +08:00 (13:19:52Z), release **475170734**:
https://github.com/wanhongqing123/MaiChat/releases/tag/v5.0.7 .
The user's explicit formal-package/publication request authorized this action;
there was one draft, no repeated publication permission request and no old-asset replacement.

Desktop source/tag baseline is `8a1c301dba6e20440bbff94443b4ffe8958715a1`.
Windows version5.0.7 and Android4.0.4/build302 Release are included. Mac is not an
asset of this initial publication: its native GUI/smoke and user-desktop permission
remain separate. iOS257 and subsequent fixes are independent mobile delivery.

## Windows actual result

New normal Release/OFF/OFF binaries were built in the owned clean consumer; no
private5.0.6 EXE was renamed. Setup and ZIP were newly packaged using the existing
scripts under the normal VS environment. Setup was statically extracted, never
executed against the user's installation. Three payloads each had87 application
files/37 application PEs and no unresolved non-system imports. All three actual
EXEs passed fresh-profile/bare-PATH smoke and reported5.0.7.

The package includes the normal SDK deployment extras rather than borrowing the
earlier private84-file payload: d3dcompiler_47, dxil and vc_redist are present.
Six canonical Skills, actual RCC model/notices, fixed code font/license, five
packaged weights and all required resources matched. Each package's actual
ORT1.26.0 DLL ran owned OCR successfully. App and Setup are unsigned, disclosed in
the notes; numeric Setup5.0.7.0 and display5.0.7-8a1c301d were separately checked.

Fresh relevant final Qt results total230 passed/0failed/0skipped: SDK49/App78/
DB41/Group18/Host33/never-show groupUI6/native owned MainWindow5. Core eight suites
also passed. First App77/1 remains: it waited on transport readiness before async
restore announced its public ready signal. A test-only exact one-signal wait
corrected that race; source/card/generation assertions were retained. The focused
old binary rerun and subsequent complete78/0 are not rewritten as first-run success.
Native owned screenshots were viewed; no paid request or real customer chat was
replayed. The running Windows user App was not replaced by this packaging task.

## Android actual Release and signature correction

The first complete Release native build took1995.5s (2001.3s including freezing),
both ABIs and their normal dependencies. Release local-UI-auth/debuggable are false,
with no Debug test Activity or defined test dependencies. All41 native libraries,
two ELF architectures and six canonical Skills in both JNI copies were verified.
Original installed302 assets/models match; only the two Release-generated ART
profiles were added. The first overly strict asset-set comparison failed on those
two generated files, which were traced to merge/compileReleaseArtProfile; its raw
failure is preserved. The corrected exact original-asset plus two-file check passed.

The initial assertion that missing Release environment variables required a new
certificate was incomplete. The existing local SDK signing identity was present
and its public SHA256 exactly matched installed302:
`87704a9ff5f7394186ca146b6303485abdc8fc594a4f8d2da9aaddc87ea00ea5`.
An explicit SDK public-finalizeDsl signing recipe verified that identity before
selecting it for the normal Release variant. No private key was exported, copied,
committed or logged; the original signing store's size/mtime remained unchanged.
The same development certificate is reused for update compatibility, not claimed
as a new production/Play certificate. A signed Release is distinct from Debug302.

The unsigned prototype was not uploaded. Signed build completed23.29s using the
fresh native cache; all unsigned product entries remained byte-identical, with
only APK signing-container data added. Signature, manifest, assets, source scopes
and Release flags passed independent static checks.

Normal device `install -r` succeeded with no uninstall/clear. Version stays4.0.4/302,
APK changes ff51c422…→79c8fb97…, debuggable true→false, UID10043 and dataDir stay
unchanged. Plain MainActivity launch succeeded, PID28866 matched twice. No normal
account/chat/clipboard data or screenshots were inspected. Existing JVM115/0 and
isolated history5/0 remain their own source/variant receipts, not a claim of full
normal-Release customer-data UI acceptance. Default-IME input delivery still fails
its explicit isolated diagnostic; physical external keyboard acceptance remains open.

## Published asset identities

| Asset | ID | Bytes | SHA256 |
| --- | ---: | ---: | --- |
| MaiChat-Setup-win64-v5.0.7-8a1c301d.exe | 855363206 | 220810200 | 7c28fd441b41ea0fb48edb72bd891186da96f1d02397e71c961564331798c1c9 |
| MaiChat-win64-v5.0.7-20261209-8a1c301d.zip | 855363253 | 262286444 | e5f3a9dd4775b187450592f592e8f452829acce7837461c16ef05fed8f5da5dd |
| MaiChat-android-arm64-armv7-v4.0.4-302-8a1c301d.apk | 855438777 | 1666525858 | 79c8fb973265e910c1394e45617a075fb0656baa55919ba70951c4ebe119b2b5 |
| release-manifest-win64.json | 855355792 | 64965 | c00099491cb09de53fc84e89af3959ac020a3bd50a9e7363f0d07ccb9e6503d4 |
| SHA256SUMS-win64.txt | 855355719 | 312 | 89c38b0f97221d79c8189ee147775c23c9abf39e1cc66ce3cbd1fa7a62cf7bbd |
| release-manifest-android.json | 855448388 | 150728 | a7c8b7033bf8b0190b6576f9dabfc833c6a91e9ca09121bd17f4c45dc4a2090b |
| SHA256SUMS-android.txt | 855448382 | 216 | b821219f43d052a6784208f2afdc4d8558bcf103970c112a167898cf5e0a21c0 |

All seven server states/sizes/digests matched local originals. Public anonymous
HEAD returned200 and exact lengths for all three binaries; GET returned200 and
exact SHA/length for all four metadata files. Anonymous latest and actual lightweight
tag both matched8a1c301d. Previous37 release bodies/assets and42 tag objects are
unchanged; the new total is38 releases/43 tags.

An own unpublished Android metadata draft initially included a hardware serial;
that draft asset alone was removed and replaced with sanitized metadata before
publication. The final public metadata omits the serial. Original local draft,
deletion receipt and final hashes are retained; no published older asset changed.
Two rejected helper attempts (missing version-reader BuildPath, and a PowerShell
Unicode-pipeline prepublication assertion) wrote no formal publication and are
separate from product/test results. The later UTF8-file publication succeeded once.

Evidence/originals: `.cache/release-5.0.7-20261209/`, including windows-final,
signed/unsigned Android build and audit records, actual Release installation,
immutable uploads, published-receipt and public-verification.json. Original WIP
Skill SHA9979a537… was restored exactly; unrelated Qt edits and user files remain.
Mac current App/PID14910 and old public5.0.6 assets are not touched by this release.

## Later Mac download append

After the user requested the missing Mac package, its already-built normal DMG
and two metadata files were appended to the same release. This does not depend
on permission to occupy the user's desktop or restart the running App. Original
seven assets and the tag remain unchanged; current count is10. Exact original-byte
relay, public hashes and unperformed GUI/smoke/install limits are recorded in
`2026-12-09-macos-release-5.0.7-append.md`.
