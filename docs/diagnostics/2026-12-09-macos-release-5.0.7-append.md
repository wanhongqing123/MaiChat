# Mac 5.0.7 download appended to the existing release

2026-12-09, same public release475170734/tagv5.0.7. The user explicitly asked for
the missing Mac download. Publication of an installation artifact is separate
from displaying windows or replacing/restarting the user's running App. Root had
incorrectly coupled those actions into one delivery gate; that inferred gate was
withdrawn. No new desktop-control permission was assumed or exercised.

## Actual artifact and source

Mac normal Release/OFF/OFF was built at
`e9b2fa6b3ccd680df45b552f498922f0f5e3d583`. Release baseline/tag remains
`8a1c301dba6e20440bbff94443b4ffe8958715a1`. Root independently verified equal
Git trees for MaiAgent, desktop, Media, Network, Presentation and MobileAgentAdapter;
the whole repository's iOS/docs difference is explicitly retained, not called exact.

Target host receipts:10 backend targets passed/0failed in23.61s,348-file inventory,
26 application-target Mach-O dependency/architecture closure with0failures, target
minimumOS<=14.4 and deep/strict ad-hoc signature passed. The TRTC independent driver
resource architecture boundary is listed separately. The DMG's Finder layout was
generated/checked offline in staging; hdiutil verify returned0 without mounting
or opening Finder. It is not Apple-notarized.

EXE SHA256: `c8db9f78eaacecb1dccd753a94831289cc47b7c62d89d9c7271540482f103e40`.
GUI, ordinary smoke and actual user-App installation were not run. Existing
PID14910/EXE13c74… remains the last confirmed unchanged Mac App. Publishing the
download does not claim Cocoa/customer-workflow acceptance or installation.

## Transfer failures and original-byte relay

The Mac's direct gh upload exited1/unexpectedEOF; both small metadata uploads
succeeded. A delayed failed DMG starter855598515 then appeared. The sender confirmed
the sole process had exited and no new POST was running. No failure was treated
as a completed binary upload or fixed by repackaging/resigning.

An IM whole-file send was accepted on the source, but had not appeared at the
receiver. The previously proven20,000,000-byte chunk route was used:13 parts,
the last1,071,687 bytes, maximum two in flight. Every source and saved copy matched
the per-part manifest before each ACK. Arrival order differed from part order;
mapping used SHA, never filenames or arrival sequence. Whole reassembly was exactly
241071687 bytes and SHA791346fe… matching the original DMG.

Only own failed starter855598515 was deleted. An immediate cached collection still
showed it and stopped the first helper before any replacement POST. A cache-busted
direct GET and independent GitHub connector returned404; the subsequent unique
binary POST succeeded in80.95s. No old published object was deleted or overwritten.
Original failure, per-part receipts, assembly SHA and the final upload are retained.

## Public appended assets

| Asset | ID | Bytes | SHA256 |
| --- | ---: | ---: | --- |
| MaiChat-macos-arm64-v5.0.7-e9b2fa6.dmg | 855701563 | 241071687 | 791346fe1813000fd193409ebc242905e0ab8001e7c7b1bfb262a8d38611b8b8 |
| release-manifest-macos.json | 855596537 | 78139 | 22f13293efe8457fb338f05ad26b37223a51aba52c77e82973159a69f6bc518a |
| SHA256SUMS-macos.txt | 855596539 | 199 | 39ea98fc49a7f8c5e0ea496d2fdfd75ba4f41f1e6b64acda4ee87f38eabc161e |

All three server states/sizes/digests matched originals. Anonymous DMG HEAD200
matched its full length; both metadata GET200 bodies matched exact SHA/size.
The release now has10 assets. Original seven Windows/Android asset IDs, names,
states, sizes and digests remain unchanged; tag8a and original publication time
remain unchanged. Title/notes were updated to include Mac and its actual limits.

Direct download:
https://github.com/wanhongqing123/MaiChat/releases/download/v5.0.7/MaiChat-macos-arm64-v5.0.7-e9b2fa6.dmg .

Evidence and original-byte DMG are in `.cache/release-5.0.7-20261209/mac-append/`.
User-provided inputs, final originals, small receipts and unrelated WIP are kept.
No UI, proxy, current App, clipboard, account/chat data or existing release tag
was modified by the relay/publication work. Any actual GUI/update/restart remains
subject to the user's separate desktop-operation choice.
