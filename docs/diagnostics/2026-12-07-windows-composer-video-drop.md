# Windows IM video-file drop acceptance

## Request and expected interaction

On 2026-12-07 the user reported that Windows cannot drag any video into the message
editor, while Mac can. They clarified that rejection happens during dragging,
before insertion/sending. Preserve an existing text draft, drag a local video into
either the editor body or its frame, show one inline video attachment, and keep the
original file intact. Sending must use the original video payload and current peer.

The user's Windows running EXE/version/integrity level was not supplied; no normal
`maichat.exe` was running on this Windows verification host when checked. This
acceptance uses Windows 11, Qt 6.12, native Windows QPA and owned test profiles,
files and windows. No user clipboard/account or paid/model task was accessed.

## Proven gaps and shared change

Ordinary IM uses `ComposerTextEdit`, which accepted local files only on its viewport
and accepted the proposed action without forcing Copy. Creator's `PromptEdit`
already forwarded frame events and negotiated Copy explicitly. Its behavior is now
in the shared editor; Creator's duplicate overrides were removed while its MIME
consumption/text-input/IME observations remain.

The shared local-URL drag path dispatches frame and viewport through the same
handler, accepts Copy only when offered, and invokes the existing MIME insertion
once. The page handler still owns file eligibility, media classification and errors.
Plain text/Markdown paste continues through the existing literal-text path. A
derived observer reuses the protected local-URL classifier; no public tool/protocol,
decoder, upload or account logic was added.

Against original product `0f2703e10ead48e7b83563572268ee353072944d`, the explicit
Qt-boundary RED returned **9 passed / 12 failed / 0 skipped**. Frame Copy drops were
rejected, viewport Move+Copy remained Move, and Move-only was incorrectly accepted.
The first CTest run returned 8 without visible Qt output; it is retained but is not
used as logical RED evidence. The registered test now writes explicit Qt output
using the project's existing convention. A first combined build also exposed the
classifier's private visibility when reused by the derived observer; the original
compiler failure is retained, and visibility was corrected to protected.

## Verification

- Shared boundary tests cover frame/viewport × Copy/Move+Copy/Move-only × existing
  file/folder/missing local URL, plus literal paste fallback. Native Windows GREEN:
  **21 passed / 0 failed / 0 skipped** before adding OLE acceptance.
- Actual Windows `QDrag::exec` plus native pointer input then exercises the OS
  drag loop on owned source/target windows. Every input point is checked against
  the owned process/window; a watchdog bounds cancellation/release. Both viewport
  and frame start with proposed Move and return Copy, dispatch once, preserve source
  bytes/draft and pass ownership guards without timeout. Complete run including
  these two Windows-only opt-in rows: **23 passed / 0 failed / 0 skipped**.
- Ordinary IM has four `.mp4/.mov × viewport/frame` rows using a valid tiny video
  copied to an owned Unicode/space path. Production MainWindow creates one inline
  video chip, retains the caption, generates the cover and reaches FakeClient's
  video-send API with the exact original path, not its file-send API. Source bytes
  and SHA remain identical. With existing file/image-drop checks:
  **8 passed / 0 failed / 0 skipped**. All four window captures were inspected.
- Creator's existing reference-drop, Copy negotiation, literal-text and busy-steer
  checks: **10 passed / 0 failed / 0 skipped**. The two OLE screenshots and their
  action/ownership JSON were inspected.

Evidence root `.cache/video-drop-windows-20261207/`: original `red/` logs,
`green-r2/`, `green-native/native-ole-*`, `green-business/native-im-video-*` and
frozen raw source manifests. `MAICHAT_RUN_NATIVE_FILE_DROP=1` explicitly enables
the guarded Windows pointer tests; `MAICHAT_NATIVE_FILE_DROP_EVIDENCE` retains
their screenshots and JSON. `MAICHAT_VIDEO_DROP_CAPTURE_DIR` captures production
IM attachment UI. Mac compiles only the shared boundary rows, not Windows inputs.

## Boundaries

The native source is another widget in the same owned process. It proves Windows
OLE routing, not Explorer-specific provenance, external process integrity behavior,
or the user's uninspected installed build. IM sending uses FakeClient and never
sends to real contacts. The same valid fixture is copied under both suffixes; this
is not a matrix of all containers/codecs. Media support and SDK payload rules remain
the existing Mac/Windows rules. Final normal exact-source build/package/startup
proof follows separately; no user runtime or public 5.0.5 asset has been replaced.

## Exact normal Windows package

Product commit `005e4453a714c67c9f37f0a5ef991ca68a1218b8` includes sidebar ancestor
`fb844e28`. The established Windows lane fast-forwarded to that exact commit after
binding every tested candidate file to its committed bytes (newline-normalized
comparison plus both raw hashes). No product change followed the passing tests.

Normal Release `maichat` passed with fake client/local preview **OFF/OFF**. Its
post-build deployment and dependency verification completed before app startup.
The canonical committed Skills and known Qt/icon overlays were checked by the
existing source guard; Root's paused Skill draft remains unchanged.

- EXE: 191,293,952 bytes, SHA-256
  `0da69bf9c471781540c966b71e5a062039c2f9c26e8adc7ea1cbce4e9f29d813`.
- Private ZIP: 262,128,209 bytes, SHA-256
  `b461f1a0ef0d03444d8f51533bc59086c91e71f2f6e0cc0d774cb905b3b41f7c`.
- Complete staging and actual ZIP extraction each have 87 exact-hash files and
  37 application PEs, with no missing non-system imports.
- Bare-PATH owned-profile smoke: staging PID 17980 / exit 0; actual ZIP extraction
  PID 84184 / exit 0, both with the exact EXE SHA above.

`.cache/video-drop-windows-20261207/final-proof.json` binds tests, native OLE JSON,
four inspected IM screenshots, source binding, normal build, PE manifests and both
smokes. The private ZIP remains in `final/dist/`. After proof, only the two owned
staging/extraction directories (870,140,294 bytes) were removed; `cleanup.json`
records the guarded manifest/hash checks. Raw failures, small evidence and active
build output remain. User desktop Apps, account data, other-task artifacts and
published 5.0.5 assets are unchanged. Mac shared-code verification is recorded below.

## Received independent Mac acceptance

Mac's actual Cocoa results for the same `005e4453` product are committed in
`2f5d6668d74ede7e8a076344ee4529a1947a09d6`; exact Creator rows are added by
`fb8e4fddc860d640c2e5b0b595c3f1b86e2774ce`. See
`2026-12-07-mac-sidebar-scroll-and-video-drop.md`. Root read back both commits and
checked the row counts against source; no Cocoa execution is claimed on Windows.

Mac reports sidebar **10/0/0**, shared Composer **21/0/0**, IM video **8/0/0** and
selected Creator **15/0/0**, plus normal Release OFF/OFF build and independent
profile smoke exit 0. Mac EXE: 182,918,872 bytes, SHA-256
`7482b99fcc2341fa324952f8c11321b69ce3ca5271736505f6ff643865899fdc`.
The Windows-only OLE rows were not run on Mac; Finder native dragging remains
untested. Neither user's running desktop App has been replaced.

Creator's counts differ because selections differ: Mac runs the same 2 file-drop
and 4 Copy rows, then `composerTextMimeUsesOnlyLiteralText` (6 rows) and
`busyComposerAcceptsOrderedSteeringWithoutStopping` (1), plus init/cleanup (2),
total 15. Windows' selection uses a different plain-text function and busy-drop
function, total 10. This is not an unexplained platform/font count discrepancy.
Peer receipt and source/document verification are retained in
`.cache/video-drop-windows-20261207/received-mac-receipt.json` and
`received-mac-validation.json`; the original receipt is preserved separately.
