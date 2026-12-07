# Android ordinary IM image/content alignment

## Reproduction and expected result

On 2026-12-07, independently check Android after an iOS thumbnail alignment report.
In an ordinary incoming IM conversation, place text above an opaque portrait image,
then a landscape image with a wrapping caption. The image's visible leading edge
and its caption should begin at the ordinary message content edge. Keep the image
background-free and fully fitted; dates and failure indicators must remain inside
a narrow row. Clicking the thumbnail must still open its image and return to that
same source row.

This is Android-specific evidence, not an inference from the iOS screenshot. The
connected target was PKD130 / Android 15, serial `89VCD65LEYTGROW8`, density 2.
All synthetic UI used the separate `com.kongshang.maichat.isolated` package with
normal authentication configuration (`USE_LOCAL_UI_AUTH=false`). No real IM
message was sent, and no normal-account data or clipboard was inspected/cleared.

## Cause and minimal change

Baseline source was `8b6d9f17f0895671419dbe1523b31f8dbf785752` (Android build 298).
The production `MainActivity.messageBubble` gives ordinary text 13dp horizontal
padding, but image bubbles intentionally have no shell padding/background.
The native production-row factory reproduced image pixels at x=0 versus ordinary
Markdown content at x=26px for both 340dp and 240dp rows. All four incoming cases
failed the same alignment assertion. Six original screenshots and observations
were saved before the assertion; the first nonzero test result remains retained.
Coordinates are relative to the row; the normal message list's common 12dp inset
does not change their difference.

Give only image bubbles 13dp external margins on both sides. This moves image,
caption and any quote together, preserves zero bubble padding/null background,
and reuses `MaiImageMessageRow`'s existing margin-aware width budget. Incoming
image pixels and text content now both start at x=26px. Outgoing date/status remain
right aligned and images shrink proportionally when metadata needs space.
The preview already reads the actual thumbnail screen frame and drawable matrix;
there is no preview-origin product change. Android build number is 299 (4.0.4).

## Verification and evidence

- Native first GREEN: 6 tests / 0 failures, including the six alignment cases,
  the existing four delivery-status regressions and production thumbnail preview.
- JVM: 27 tests / 0 failures / 0 errors / 0 skipped across thumbnail, image row,
  preview, attachment caption, message list and quote suites. The new row case
  exercises external margins, nested padding, quote, long date, pending status,
  both directions, both aspect ratios and 180→240→420px width restoration.
- Native preview uses the real incoming message row and its actual click listener.
  Captured origin equals the displayed thumbnail frame; the composed preview
  contains the unique source marker. Back returns to the same row/thumbnail/frame.
  Before and after screenshots are byte-identical. All nine GREEN images were
  inspected, including narrow captions and the failure indicator.
- Review strengthened the test so an absent/hidden/empty caption or absent FAILED
  indicator cannot silently skip geometry assertions. That final test-only APK is
  checked separately against the same frozen product APK: 1 test / 0 failures,
  all six captured cases passed (including caption visibility and narrow wrapping).

Local evidence root: `.cache/android-media-alignment-20261207/`. Original RED and
GREEN APK SHA/size, raw source hashes, installation hash readbacks, native logs,
PNG/JSON captures and unit XML are retained in `*-build.json`, `*-device.json`,
`*-evidence/`, `unit.json` and `unit-results/`. Gradle logs/receipts remain in the
existing `.cache/android-video-scrub-20261201/` tree under unique
`android-media-alignment-*` names. The paused builtin-files Skill draft was
restored byte-for-byte and with its original modification time after each build.

## Delivery boundary

Normal build 299 packaging and preserved-data installation are recorded separately
after verification. At the native-test stage, normal build 298's installed APK
SHA remained `46b6c260c3aec9717911cd18ed8867f3a20c9f5c515a09f9bbbf54d0e83e4562`.
The owned factory does not start `MainActivity.onCreate` or an SDK session. Native
quote sender lookup is excluded because it needs a session; quote width behavior
is covered by the JVM case. The preview test invokes the production click listener;
it does not claim hardware touch hit testing, intermediate animation-frame review,
gallery swiping, rotation or a new real two-account IM exchange. iOS/macOS and Qt
are independently owned by the Mac collaborator. Public 5.0.5 assets are unchanged.
