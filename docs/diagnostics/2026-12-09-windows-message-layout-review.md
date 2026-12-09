# Windows independent review of the desktop message layout repair

Date: 2026-12-09, Asia/Shanghai. Reviewed and built source: `75ea803f09f4f0a0cead0333bdeee9e24e7dbf42`. This is the Windows consumer's evidence, separate from the Mac author's runs.

## Reproduction and expected behavior

1. Open an owned sparse private conversation, switch A/B/A: the latest row should sit near the composer, without a large blank beneath it. Empty conversations keep the original empty state.
2. Follow Creator's actual timestamp update order: construct a short Chinese row without time, clear/set its final-fragment time. If the measured text and time fit, they must remain on one line across three font families and four presets.
3. Create image/file captions, including late attachment updates: the time must remain inside the common bubble directly after the caption. Keep attachment identity, action leases and ordinary voice/video behavior.

No user chat/database/clipboard or credential was read; tests used owned local fixtures. No paid model request, remote computer discovery, user process replacement or public release mutation was used for this review.

## Static narrow review

No new confirmed P1/P2 finding in the two product CPP changes. `setTimestamp` reuses available-width measurement; that path does not recursively update time or rebind actions. Inline caption time is limited to the real image/file caption body, with tool/permission transitions retaining their existing behavior. MainWindow replaces the expandable tail with a zero-height insertion sentinel and uses bottom alignment only for nonempty conversations; incremental insertion indices remain valid. The folded fixture waits for the authoritative 110 local messages before opening, without relaxing its 30/115 or folding assertions. The author's original 106/30 baseline reproduction remains in the Mac record.

## Actual Windows runs

Reused `.cache/r311/src` / `build-msvc`, clean exact source except the preserved Qt submodule state, normal Release/OFF/OFF. `maichat`, `conversation_message_view_test`, `main_window_layout_test` build/link/deployment passed (37.999s).

| Run | Result | QTest elapsed |
| --- | --- | --- |
| Complete common row, offscreen | 59 pass / 0 fail / 1 existing opt-in capture skip | 3.234s |
| Related MainWindow, offscreen | 12 pass / 0 fail | 6.884s |
| Common row, native Windows | 16 pass / 0 fail | 0.641s |
| MainWindow, native Windows | 7 pass / 0 fail | 7.309s |

Counts include setup/cleanup. The native row run covers all 12 late-timestamp font/preset cases, caption time and raw-source/row identity. Native MainWindow covers sparse entry/reentry, sent metadata, attachment time, peer-switch Paint stability and older-page anchor. A/B/A bottom gaps are 22px, history anchor Y396→396, and eight sampled tail Paint positions remain Y573. These runs are self-owned windows, not control of the user's normal App.

Test binary SHA256:

- Row: `b0d38be799aaa23a17d728ef3371efcd54f0924f3d6c0560b55ba04965b6c8e9`.
- MainWindow: `7244b3eb1a7ea86dcb2d6e1735f29880270f725f1077c6dd5c37bd881f7ae9e1`.

Receipts and build logs: `.cache/core-stream-failure-20261208/message-layout75-*`. Raw QTest logs, source pin and images: `.cache/message-layout-20261209/windows75/`. Viewed native images `native-row-shots/short-time.png`, `caption-time.png`, `native-shots/sparse-a.png`: Chinese glyphs render, short text/time share one line, caption/time share one line and latest sparse row is close to the composer. Offscreen screenshots initially showed missing Chinese glyphs; they are only geometry evidence, not Chinese visual acceptance. Native Windows images resolve that environment limitation. The original optional capture skip and temporary-directory cleanup warning are retained.

## Release boundary

The desktop version is advanced separately to 5.0.8 after this review. This document does not claim a 5.0.8 package has been built, published or installed. Preserve 5.0.7's ten assets/tag and all unrelated working files. Mac native GUI/actual user-window acceptance and normal user installation remain separate from compilation and publication.
