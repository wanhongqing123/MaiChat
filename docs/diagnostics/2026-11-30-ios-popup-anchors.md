# iOS message actions and logout confirmation position

## Request and baseline

The user reported two popups at the top of the screen: the IM message
quote/select/forward/copy menu, and logout confirmation. These are separate
implementations: ChatView.swift positions a custom menu from a bubble frame in
a named coordinate space; SettingsView.swift attaches the system
confirmationDialog to the complete List. Base source is
866a7e9bfaf2532026c102dc44a6873c08c39252.

Root received and viewed the 1290x2796 user image (491209B, SHA256
cdc5662c68513c1b610ab8fa7f43c977a9f9b63f1fc5c55378e25c837ab7b199).
The outer IM menu is clipped in the navigation region; the embedded logout
image shows confirmation above the profile while logout is near the bottom.
The embedded version label is 4.0.4/build238. This is not evidence of the
current outer screenshot's device/OS or running executable identity. Private
user images are not added to the repository.

## Owned normal-App observations

Root supplied two focused cases in MySettingsUITests and a guarded Simulator
sample in the existing normal AppBarsLayoutUITestRoot: an owned long message,
a generated blue image and trailing text. The sample needs the new menu-position
flag, existing my-settings/app-bars flags and a valid test UUID. It reads no user
history, credentials or image files. Tests only dismiss menus/confirmation;
they do not quote, select, copy, forward or actually log out.

Mac ran the first combined cases in its normal App while Task UI work was
independently in progress. Chat/Settings presentation source was unchanged:

- IM menu appeared and was hittable. Window430x932; header(386,67,34,34);
  image(156.33,581.33,135,180); press(223.83,671.33);
  quote(66.33,425.67,86,74); copy(324.33,425.67,86,74).
  The distance check failed at208.67 versus190. This reproduces a displaced menu,
  but not the user's top-clipping scene, and must not be described as such.
- The owned logout screenshot visibly places confirmation above the profile.
  The test stopped while reading confirm.frame because two nested system Buttons
  shared the identifier; it had not reached the position assertion. Root changed
  only that query to firstMatch, retaining the bottom-half assertion and timeout.
  This first attempt is a selector/precondition failure, not yet the assertion RED.

## Next decisive observation

The menu's source bubble frame and overlay local origin must be compared before
changing positioning. A debug-only Simulator trace under the same owned flag/UUID
records sourceFrame, viewport size, overlay frame in the named space, global frame
and chosen center. It contains no message text, images or account fields and does
not change layout or anchor computation. A navigation/safe-area origin mismatch
is a hypothesis pending those values, not a proven root cause. No distance limit
has been relaxed to obtain a passing result.

The corrected logout selector must run against the original Settings source
before its anchor is changed. Both focused cases retain screenshots and frame
metrics, with prior preparation failures preserved. Root owns Chat/Settings and
MySettings tests; Mac owns Task Model/View/new types and aggregates disjoint
AppUITestSupport fixture hunks. No device install, public Release, live model or
backend operation is part of this work. Final fixes/results remain pending.

## Corrected-selector RED and menu origin measurements

The firstMatch-only test correction reached the original logout position
assertion. Actual window430x932, source logout(20,766,390,52.33), confirmation
button(111,217.33,208,48): confirmation midY241.33 is above window midY466.
This is now an actual position RED, distinct from the retained selector failure.
The candidate changes only the confirmationDialog presentation source from the
whole List to the visible logout Button, preserving the original account action,
binding, roles, message, disabled state and cancellation. Read-only independent
review found no blocker; the same normal UI test result is still pending.

The menu observer reported source(156.333,458.333,164,180), viewport430x839,
overlayNamed(0,0,430,839), overlayGlobal(0,59,430,839), center(238.333,408.333).
The observed menu closes geometrically with center plus59. The observed image
frame still starts at581.333 while sourceY plus59 is517.333, a64-point gap.
Thus a nonzero overlay named-origin hypothesis is disproved for this run;
subtracting that origin cannot fix the source discrepancy. Additional gated
source-capture observations compare the bubble's named/global/current cached
rectangles at pressing, without changing position or adding a constant offset.
The source-capture path must be resolved before an IM product correction.

The unchanged logout position case passed after the Button-anchor correction
in9.540s. The confirmation frame moved from(111,217.33,208,48) to
(111,705.33,208,48), with the same source logout frame(20,766,390,52.33).
This closes the owned RED/GREEN placement comparison; it is not a user-device
installation claim. The independent IM case remains unresolved.

The source pressing-state onChange trace emitted no line while the menu still
appeared. Absence of that observer output is not evidence of a zero frame.
Read-only inspection found no inner image long-press handler: the image's native
button handles touchUpInside only, and menu dispatch is through the outer
long-press perform or accessibility action. A later gated probe observes those
actual dispatch boundaries and pressing callbacks directly and re-reads the
captured GeometryProxy there. Named/global/cached values remain observations,
not automatically trusted live UIKit bounds. Layout/position is still unchanged
for this IM probe; no fixed64-point adjustment was introduced.

## Decisive dispatch boundary and IM candidate

The actual long-press dispatch emitted image=true and passed/cache y458.333,
while a synchronous GeometryProxy read at that same boundary returned named
y522.333 and global y581.333. The global position exactly matches the observed
image accessibility frame. The menu then received the older458.333 value.
This proves a stale captured frame in the reproduced case, rather than zero
geometry, an inner image-specific long-press handler or a nonzero overlay origin.

The IM candidate stores a geometry reader closure when the bubble appears,
reads it synchronously in the actual long-press perform callback, and clears it
on disappearance. The old cached frame remains only the existing fallback.
The menu placement formula, gestures, distances and timeouts are unchanged;
there is no64-point constant compensation. The same original position case
must now verify the new source value and menu placement. This candidate has
been supplied for normal compilation/runtime validation, with GREEN pending.

## Final verified source and delivery boundary

The same original IM case passed in12.358s without changing its distance or
visibility assertions. Passed source equals current named y522.333/global581.333;
the retained old cache is still458.333. Menu center moved from408.333 to472.333,
quote/copy frames moved from y425.667 to489.667, and the press-to-menu distance
changed from208.667 to144.667. Root read the original small logs/metrics and
viewed both final owned IM and logout images. The original user's top-clipped
scene was not identically recreated; the demonstrated stale-frame defect and
the independent logout anchor defect were fixed and tested within that boundary.

Temporary coordinate probes were then removed. Final ChatView.swift contains
only12 added lines/one replacement over base, canonical SHA256
9d28b73fe8234423497637567a0da2fd19de25127d372a36e7c83bd4cd09babd.
The normal probe-free Debug App built0/28.261s and the same IM case passed again
(14.530s wall), showing the fix does not rely on diagnostic State. Settings and
the final two-case test TU kept the same bytes as their verified runs.

Both popup inputs were included with the nine frozen Task inputs in one final
normal unsigned Simulator Release compile/link, exit0/130.500s, SDK27.1/min16,
arm64. It was not installed, signed for delivery or launched. Its Mac-reported
executable SHA is
b7c29ca4a5f17fb288f6f24dd1fb20a3693aaf1c06a89b453e4047ff6038b093.
Root verified the source/logs-only safe-proof package548180B/SHA256
c6a1dc51dc565de3ad2a385cf015af89a63628b54e0f1b5ee0a4fd2d3996ffad,
all49 members and all twelve final source fingerprints against its working
source. Large binaries/video were not attached; Root does not claim independent
rehashing of those Mac-retained artifacts. All original selector/preparation and
position failures remain separately preserved.

The owned iOS26.5 custom Simulator was shut down successfully and the default
device-set plist fingerprint is unchanged. This is source plus normal owned
Simulator verification, not acceptance on the user's current device/OS or an
update to their installed App. No model, backend, signing/profile, public Release
or user-data operation was performed for these fixes.
