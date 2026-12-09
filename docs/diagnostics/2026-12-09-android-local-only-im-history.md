# Android ordinary IM: local-only history

2026-12-09, Windows build host and owned physical PKD130 / Android 15, serial
`89VCD65LEYTGROW8`. This record distinguishes JVM production-route controls,
isolated native controls and the normal installed app.

## Requirement and source

Entering/re-entering ordinary private/group IM, earlier pages, host history reads
and directory refresh must not actively request SDK message history. Sending,
realtime/automatic offline receipt and durable local ingestion/ACK remain.
Contact/group/member metadata, explicit deletion, authorized media retrieval,
Creator cross-device source/session sync and local `restoreToolHistory` remain.

`RemoteIMSessionController` uses its existing IO executor, SQLite group keyset and
merge for both initial and earlier reads. The local completion releases loading
and host waiters. Dedicated remote group cursors and body backfill from joined
group refresh are removed. Unused Tencent history adapter methods are deleted;
normal main Java has no SDK `getC2CHistoryMessageList`, `getGroupHistoryMessageList`
or history cursor-finding call. No second history engine or parser was introduced.

The JVM fixture holds/counts SDK methods below the real TencentIMClient while
driving the production controller and real SQLite. Five controls cover local
first entry, re-entry, equal-time keysets, host completion and metadata refresh.
Foreign-owner data remains excluded. The broker does not fake the history store.

## Actual failures and verification

Before the product change, the final usable RED fixture had five real policy
failures: loading/waiters stayed blocked, a directory refresh requested SDK history,
and the earlier-page result stayed twenty instead of forty. Raw XML is preserved
as `.cache/local-only-history-20261209/android-red-r3-results.xml`.
Earlier compilation-access and Windows long SQLite WAL path failures are preserved
separately and are not counted as policy RED. A test-only short owned database
context fixed the path issue without changing production journal mode.

The first same-controls GREEN plus existing automatic-history controls was 15/0.
An expanded related run was 115 tests / 3 failures. Temporarily restoring exactly
the two old production Java files and running those three classes reproduced the
same three failures among fifteen tests. Candidate bytes and the protected Skill
draft were restored in `finally`. These were old fixture/schema/view-lifecycle
drift, not reclassified by assumption. Their narrow corrections and an additional
first 14/1 failure are documented in
`2026-12-09-android-history-regression-fixture-drift.md`.

After those test-only corrections, the expanded production-route/host/group/tool
set actually ran 115/0, zero errors or skips. Raw XML and counts are retained in
`jvm-regressions-final/` and `jvm-regressions-final-counts.json` under the same cache.
Independent source reviews found no confirmed new P1/P2 and no weakening of the
original fixture selection, independent field paging or Unicode assertions.

## Native boundary

The isolated product APK was newly built from these product inputs, with local UI
auth disabled: SHA256 `9b6549c6b51016d981c52293b2ab006b02e257170104b34e826ba445512353c0`.
The first five-case native run was 3/2: private SQL, ordinary group SQL/anchor and
Creator controls passed; the old positive held-finger case failed before page
release on focus, and the new exhausted/re-entry case failed before demand on
source visibility. These original failures are retained, not called a clean run.

Adding observation alone left the original held-finger actions and assertions
unchanged; that entire case then passed, retaining actual source 0100, focus,
selection, position compensation and <=1 native pixel. The first focus failure
remains a recorded precondition failure without a proved product cause.
The new re-entry observation traced an initial native fullScroll animation
overwriting a programmatic fixture position. Its correction uses public latest
geometry and the existing real newer gesture before positioning; the detailed
receipts and framework call chain are in
`2026-12-09-android-local-history-native-preconditions.md`.

After the frame/initial-tail fixture correction, the exact re-entry control passed
1/0. The final same APK/test APK five-case native run then passed 5/0 in 54.7 seconds
of instrumentation (69.3 seconds including evidence collection). Test APK SHA256:
`aec6409e3051a0ae19b6d0a05d808600a335e43a20fcaad60721e42049b3a0d5`.
The production APK stayed byte-identical throughout. Full raw output and owned
geometry/images are in `verify-local-only-full-native.log`,
`verify-local-only-full-device.json` and `verify-local-only-full-evidence/`.
Actual held-source 0100, focus and selection assertions remain; the re-entry
control reveals cached forty while its SQL executor is held, with no additional
SQL requests; fixed source 0100 is visible at Y16 before and after. It is a
direct-demand cache control, not a substitute for the
separate real finger-input cases. Captured native group pictures were viewed.

Normal delivery will be appended after execution. Version 302 identifies this
new normal local-history product; 4.0.4 is unchanged. The only additional normal
product input versus the native-validated isolated build is versionCode 301→302.
The normal installed 301 package SHA256 remained
`4c49522b85136ab6e50e03f3d5cc3c707ddc9b506ef9b47b06ae37fbe8dae0e0`
before/after these isolated runs. No normal accounts, chat bodies, clipboard,
global IME settings or model requests were used. The separate default-IME keyboard
diagnostic remains outside these history results and is not declared resolved.

## Normal 302 delivery

Formal product source: `b6ac5eac8ad8828a91d5d7d5990bf6dc0558835c`, merged with iOS
255 source at `d5200fc1`. The Android product tree is unchanged by that merge.
Normal Debug uses the existing signing lineage, normal package and local UI auth
false. Generated BuildConfig was frozen before any other Gradle build.

Normal APK: `.cache/local-only-history-20261209/MaiChat-android-302-b6ac5eac.apk`,
1692104940 bytes, SHA256
`ff51c422eadc74b796ce29384f678678657b719ee0821e81f95d266de235b2ea`.
Static audit independently verified package 4.0.4/302, both ABIs, signature
`87704a9ff5f7394186ca146b6303485abdc8fc594a4f8d2da9aaddc87ea00ea5`,
no test dependencies defined in normal DEX, all 41 native libraries, all six model
assets and all other assets byte-identical to the native-validated isolated APK.
All member CRCs/lengths were verified. A first preflight rejected the committed LF
versus recorded working CRLF Gradle hash; only exact LF→CRLF reconstruction of the
old bytes was accepted before proving the single versionCode change. That rejection
did not launch a build and is not recorded as a product build failure.

ADB `install -r` succeeded on the same PKD130, with no uninstall or data clearing.
Readback independently matched normal version302 and the exact new APK SHA;
UID10043 and `/data/user/0/com.kongshang.maichat` remained unchanged. A plain
MainActivity launch succeeded, and PID18879 matched on two subsequent reads.
This is an actual installed/running receipt, separate from the earlier build
receipt. Evidence: `normal-302-build.json`, `normal-302-static-audit.json`,
`normal-302-installed.json`, signature/badging/install logs in the same cache.

Installation verification inspected only package/process metadata, not normal
messages, accounts, clipboard or screenshots. It does not claim a live customer
workflow or the separately unresolved default-IME/system-keyboard scenario passed.
