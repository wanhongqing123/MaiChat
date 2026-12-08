# Windows 5.0.6 frozen-source release verification

## Identity and authority

The publisher is `mac-maichat`; Root builds/verifies Windows and uploads only to
the publisher's one numeric draft **472448919**, tag `v5.0.6`. Root never creates
a second release or publishes it. Frozen source is
`bc6519ad2ed4e68f578c055dd402f745b3019c82`, including the desktop version bump
and opt-in CJK strong-label fix. Earlier `005e4453` private 5.0.5 packages were
not relabeled or reused as 5.0.6 artifacts.

The existing `r311/src` main checkout and `r311/build-msvc` were reused. Frozen
trees, six committed Skills, Qt HEAD/patch bytes and lock data were recorded and
checked. The only allowed checkout exception is the known SVG newline equivalent.
Root's paused Skill draft remained SHA-256
`9979a53743b8887e6a65dffc1c428fe67ba38f30664e902b1a6e0d47cdbe1822`.
Normal Release uses fake client/local preview **OFF/OFF**, MSVC 14.44 and Qt 6.12.

## Fresh validation

Configure, source/config guard, thirteen test-target build and normal `maichat`
build all returned 0 against this exact source. The serial fresh plan ran **23
groups**, including **22 Qt runs / 397 passed / 0 failed / 0 skipped** and one
context-format console check. No previous release result or failure allowance
was imported. Markdown Document32 + HTML Renderer22 + Layout25 + Label15 = **94**;
the separate complete MarkdownView suite passed **37**.

Fresh native coverage includes ordinary IM tool grouping/details, delivery state,
sidebar retention during held drag, image alignment/preview origins, activity,
MP4/MOV drops, Windows OLE Copy negotiation, Creator batched-history lifecycle,
anchors/pending-authoritative reads and draft/reference/busy-steer behavior.
Clipboard-sensitive full Markdown checks use offscreen's local clipboard;
native action cases do not inspect or replace the user's system clipboard.

A cache-only diagnostic executable linked the same frozen product libraries with
no product/test/CMake overlay. Actual MainWindow IM and restored Creator-user
MarkdownView displayed the provided `**软解：**强制关闭` / `**硬解 NT：**保留`
text without visible stars, with two bold spans and one inline-code span. All four
actual entry/body PNGs were inspected. The 117-byte Markdown source was preserved
in both entries, actual selection APIs returned rendered text, and Fake model
requests stayed zero. This is not a real account/model request or system-copy test.

## Three payloads and official Windows assets

Portable ZIP and NSIS Setup were newly produced. Setup was **statically extracted
with 7-Zip and never executed**. Staging, actual ZIP extraction and Setup extraction
each contained **87 application files / 37 application PEs**, with no missing
non-system imports. The portable/installer usage-note text is the sole expected
file difference, retained in the original audit. Each actual `maichat.exe` ran
`--smoke` in a fresh owned profile with bare PATH and reported **5.0.6 / exit 0**.
Unsigned status and numeric/display installer versions were checked separately.
Embedded fonts/models/notices, six canonical Skills, required runtime weights and
ORT1.26.0 were checked; owned OCR ran against each package's actual runtime DLL.

- App EXE: **191294464B**, SHA-256
  `455174d1f583db00ba229099795ce5bafae529613885817901e2f84424a800a5`.
- Setup: **220681290B**, SHA-256
  `b026f54529e0ae8a574fb1ec2bdc5bdb81656f4130d572c48c32f3f415edb8e0`,
  uploaded asset **846233216**.
- ZIP: **262127884B**, SHA-256
  `fa7eabd826b89265f69b1bb2fb29a56f5cd6e292922b088f921bea91a6addff6`,
  uploaded asset **846233043**.
- `release-manifest-win64.json`: **245857B**, SHA-256
  `72e3bf83693ae366b433d40fab19552be99f1330abbd91f837ebd30c8ed3d6ec`,
  uploaded asset **846237995**.
- `SHA256SUMS-win64.txt`: **312B**, SHA-256
  `23b589514758670a2fb21122bf0aaf70fd7e05f11a86e80ecd1206b3ba84343b`,
  uploaded asset **846239374**.

All four asset states/sizes/server digests were read back as exact matches. Root
uses the numeric upload URL, with authentication only through curl stdin/in-memory
configuration; credentials are absent from commands/logs/files. Before publication,
**36 prior release objects and 41 prior tag objects** remained unchanged; the new
tag did not yet exist, so no actual published tag result is claimed at that point.

## Mac original-byte relay

Mac's direct upload paths failed; the publisher explicitly authorized same-byte
relay through IM, maximum two 20,000,000-byte parts in flight. Parts are identified
by the supplied manifest SHA, not arrival order. Each ACK follows source and saved
copy hashing. Original IM inputs/manifest and immutable per-pair receipts remain.

The twelve-part DMG assembled to **234772005B**, SHA-256
`174b7fc0685ebd3e59ba3735a8de120b91b32ff49c700a6212b995c21aced2df`,
then uploaded unchanged as asset **846160168**, `uploaded`, size/digest exact.
The expected ZIP is **235267167B**, SHA-256
`33b5c7e52964badc758e580273b726986fd8d306be49a5f38f3ecb96af7e6d40`.
At this record's creation ZIP parts05–12 remained pending and the release was a
draft. The publication addendum below supersedes that progress state. Root did not
replace the publisher's two already-uploaded Mac metadata files.

## Evidence and retained automation boundaries

Evidence is `.cache/release-5.0.6-20261207/`: `windows-final/` contains immutable
source/plan/check/build/package/resource/signature/OCR/upload receipts, original
logs, native screenshots and four official Windows originals. `mac-relay/` holds
the supplied manifest, saved parts and assembled original bytes. Standalone probe
source and compile/link identity are retained outside frozen product inputs.

Two initial wrapper calls used the wrong interpreter/guessed receipt filename;
they failed before packaging/GUI execution and remain logged. An OCR driver was
started before its resource-proof predecessor existed; it executed no OCR, and
the later correctly ordered run passed all three copies. The outer PowerShell
redirector reported status1 on the preserved SVG newline warning even though both
actual packaging children returned0, wrote a complete receipt and independent
payload verification passed. These boundaries are included in the manifest; no
product assertion was weakened, no artifact was repacked to conceal them, and no
fresh functional-suite failure occurred. User desktop Apps/account data and old
5.0.5 assets were not replaced. At that checkpoint publication and public anonymous
verification were pending the final Mac ZIP and the publisher's eight-asset check.

## 2026-12-08 publication readback and owned cleanup

Mac completed its original ZIP upload directly, then published the sole release
at **2026-12-07 16:14:02 UTC / 2026-12-08 00:14:02 CST**. The final ZIP is asset
**846329749**, **235267167B**, SHA-256
`33b5c7e52964badc758e580273b726986fd8d306be49a5f38f3ecb96af7e6d40`.
Root stopped the relay permanently: no further parts were assembled, no second
Mac ZIP was uploaded, and no published asset was replaced.

Root independently read the public API and actual tag/latest on resume. Release
**472448919**, tag **v5.0.6**, target/tag commit
**bc6519ad2ed4e68f578c055dd402f745b3019c82** and all eight uploaded assets matched.
The four Windows asset IDs, sizes and server digests matched the retained upload
receipts. Anonymous HEAD returned200 and the expected Content-Length for each of
the four binary packages. Anonymous GET returned200 for all four metadata files,
whose bytes and SHA-256 matched their originals. The prior **36 release objects /
41 tag objects** remained unchanged. Public verification evidence is
`.cache/resume-20261208/public506-proof.json`; its script and downloaded public
metadata/headers are retained beside it. The published download is
<https://github.com/wanhongqing123/MaiChat/releases/tag/v5.0.6>.

After that readback, Root removed only the three owned Windows staging/extraction
trees and sixteen saved relay-part copies: **283 files / 1,620,104,671B**. Exact
absolute containment, ancestor/descendant reparse rejection, copied-part manifest
size/SHA, absence of executing binaries under the targets, and five retained
official-original size/SHA checks ran before deletion. All five originals and the
paused Skill draft were rechecked afterward. The dry-run and applied inventories
are `cleanup506-dryrun.json` / `cleanup506-applied.json` under the resume cache.
The first dry-run stopped before mutation on a PowerShell dictionary-property
aggregation error; the helper was corrected and rerun before applying cleanup.

The four official Windows files, assembled original Mac DMG, small evidence,
active build/runtime and unrelated WIP remain. Original IM input files outside
this task cache were not touched. This completes the Windows release delivery;
post-5.0.6 feature work does not change the frozen release source or its assets.
