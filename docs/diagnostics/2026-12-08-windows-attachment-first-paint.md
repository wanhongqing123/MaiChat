# Windows attachment width before first paint

## Reproduction and evidence

2026-12-08, Windows11 / MSVC14.44 / Qt6.12.0, normal Release
`MAICHAT_LOCAL_PREVIEW=OFF` / `MAICHAT_USE_FAKE_CLIENT=OFF`. Base source is
3533cd6becfaebefe43f8eaa8c0ab80d653e15c0 (product source871d871f8).
An owned ordinary-IM peer contains three sent attachments:160x90 PNG, local MP4
with an old placeholder cover, and a text file. Each has a caption and internal
timestamp. No account data, real model, upload or user running App is involved.

The existing timestamp-inside test passed, but its immediate capture showed all
three bubbles as narrow vertical strips. Adding eventual media containment alone
also passed: the image bubble initially had width/max36, despite minimum-size
hint308 and image width280, then became normally sized after queued events.
That observation alone could not distinguish forced-grab timing from a visible
product frame, so no product change was made from the first screenshot alone.

A test-only observer installed on the three actual media widgets before show then
captured their `QEvent::Paint` geometry. The unchanged product produced six
`contained=false` samples followed by six true samples: **2 passed /1 failed**.
Thus the first native paints did clip the media, although final layout recovered.
The original failure, eventual-only result, source/EXE hashes and images remain in
`.cache/windows-post506-20261208/attachment-width/`.

## Cause and minimal change

`MainWindow::eventFilter` deferred viewport-resize bubble-width calibration through
a zero-delay timer. The first paint could therefore retain the constructor's
narrow maximum width. Width calibration now occurs synchronously on the actual
viewport resize, before child painting. This does not read history, decode media,
rebuild a conversation or dispatch nested events. Existing top-level deferred
caption/search/dock updates remain in place.

The existing timestamp slot now also checks that each media rectangle fits inside
its bubble, each of the three media types actually paints, and every observed
native media paint is contained. Merely keeping the
timestamp inside, or checking only the final dimensions, is insufficient.

## Validation and limits

Same-case native Windows rerun: **3 passed /0 failed /0 skipped**; all six actual
media paints were contained, and final media/caption/time screenshots were viewed.
The image bubble was388px wide with maximum850, image content360px wide. Same
test EXE SHA-256:
`2ebadfe7fadf02351ce13ea0163a9c5257fff0faeae6b07a45b4dda2ab600a08`.

Related native run: **15 passed /0 failed /0 skipped**, covering the attachment
case, actual-paint peer-switch stability, upward-history reading anchor, incoming
portrait/landscape/small pixels and preview source at UiZoom1/2, both compact-text
data rows, composer resizing and restored long-message layout. The first failure
was retained; no assertion was relaxed.

Independent review found no blocking product issue. It identified that a combined
nonempty Paint list could not prove all three attachment types were observed.
The observer was tightened to require nonempty and entirely contained samples
separately for image/video/file. Final same-related-run result is again **15/0/0**;
its actual test EXE SHA-256 is
`e0a9142f3a00a35b9a414eaf8609a156ca233f933fab5ffd24a1ab181162722b`.

Product source raw SHA-256 before commit:
`bee8b372ca6ed3fc79af8f5a2cf975f22f00c9a878a8601f0e6ca2a4c9c68d8e`;
final test source raw SHA-256:
`f1fbebf02df53dfd7b2931d8a2f0c0ffef944affe98901ce48f81a93f7365161`.
All tests used the ordinary registered Windows runtime wrapper and fresh owned
profiles. The isolated consumer retained only its recorded Qt/icon preparation
and this explicit product/test overlay. Normal App packaging and Mac verification
are separate; neither is claimed by these native widget results. Published5.0.6
and the user's running desktop App were not replaced.
