# Desktop earlier-history action styling

## Request and expected operation

The user marked the bare centered load-earlier text in creation center as too
plain. From an existing conversation with earlier messages, show a recognizable
lightweight action, retain its click/pagination behavior and preserve the reading
anchor when older rows are prepended. Hide it when history is exhausted. Remote
pending reads must retain their existing request/freshness/error/timeout guards.

Baseline is9efa91bf26d760e0d90e01b1b75818deac7f11f5. AgentChatPanel and
RemoteAgentPanel each used a flat QPushButton occupying the entire row. The local
read is synchronous; the remote panel already disables its history button while
historyInFlight and re-enables it on the existing completion/failure/reset paths.
No new asynchronous local loading or error behavior is implied.

## Scope

Only three product inputs change: shared AgentHistoryButton.h and the two panel
constructors/alignment calls. The shared QPushButton subclass uses existing
UiZoom text/metrics, the existing Tabler up-arrow SVG with a system-icon fallback,
soft fill/border, rounded shape and state styling. Center alignment is directly
on the existing VBox widget item, leaving no extra wrapper row when hidden.
Local and remote idle text, local object name, clicked connections and all
pagination/cursor/request/message code remain unchanged. Only the remote caller
opts into presenting its existing disabled state as a loading label.

There are no Core, CMake, dependency, version, permission, model or installation
changes. Read-only independent review identified no blocker in the narrow source.
Root checked the220359B source ZIP, SHA256
a3353eb92d1ccc5379c723dbfb0ca52580049a778ef89a4510a0ba9dd9511291,
all7 members and both original Git source blobs. The post fingerprints are
84709b048514c9923a166bc6b70757e132cdbc77d4c6c198fa17effc62e09d6b
(local panel),33e4997c5d3db409afc3fdf4f99d5e55fc3118e0318e1fc20b39247121f61b7f
(remote panel),477f3514cb86b02444278839032d9967afd71d2c13e79d6e9a3f0942f9deeb71
(shared header).

## Normal contracts and controlled visuals

Formal Main test source files are unchanged. Selected original cases cover:

- historyOpensLatestPageAndPrependsWithoutMovingReadingAnchor
- emptyCachedSessionCanLoadEarlierBackgroundHistory
- historyStartedBeforeLiveUpdateCannotRollToolDetailsBack
- coordinatorHistoryGenerationKeepsTheCurrentLiveGuard

Mac restored both public TUs to their exact baseline bytes, normally built the
App and two targets with exit0/10.870s, then passed the original two local and
two remote slots (Qt totals4/0 for each two-slot invocation). Separate private
capture-only copies add screenshots/held synthetic history callbacks, preserving
the original assertions. Their before/after runs use the normal actual panel
classes and owned data; they are not the public test TUs or logged-in user App.
Mac reviewed wide/narrow, idle/pressed/loading/re-enabled captures. Its normal
private-profile App smoke exited0, PID52970, executable SHA
f10a673f9f6948516fb51dfa362bc72e217ae576dd5a2811d2aa646807288abe.
The initial textual/tmp versus/private/tmp containment check was false; canonical
real paths and the actual AppLog prove the same successful run used its owned
profile. That guard correction did not require rerunning the App.

Root rehashed the31885B Mac proof ZIP, SHA256
e55723360a8a77155cec4aa7b469a051407c70a6cef5a177d035e83196210547,
and all31 members. Large Mac binaries and the original20PNG set were not
attached; Root does not claim independent rehash of them. Received image-channel
previews were viewed as such, without assuming raw equality with original PNGs.

Windows normal private consumer with canonical source overlays built the App/
panel/Host targets0/26.051s and the remote-detail target0/4.974s. The same original
two local and two remote cases each exited0 through the official Windows wrapper.
This is not a clean final Git checkout or a full-suite rerun. No CSS-mirror tests
were added. Separate private normal-consumer test copies add owned screenshots
and actual QTest mouseMove; their local/remote capture cases exited0/3.588s and
0/2.453s. Root viewed wide/narrow, idle, hover, synthetic pressed rendering and
remote loading/re-enabled images. Main TUs were never edited; private copies were
restored byte-for-byte and normal App/two targets rebuilt0/14.877s afterwards.
The earlier formal results remain their original runs, not relabeled private
capture results or a claim that every rebuilt artifact was rerun.

## Hover evidence boundary

Manually setting WA_UnderMouse did not establish a rendered Mac hover color.
A separate private Mac widget probe observed mouse hits/tracking and identical
idle/hover pixels, with pressed rendering changed. Its public
QStyleOptionButton.initFrom report is not the protected QPushButton style option
or private hovering state, and window-active was not recorded. Mac hover color
therefore remains unverified; no Qt/product changes or additional probe loops
were used to force a green claim.

Windows real mouseMove images show10932 changed pixels only within button bbox
(624,93,876,138) for both actual panels, and Root visually confirmed the blue
hover fill/text. The local QtTest log also records underMouse/enabled/WA_Hover/
tracking/activeWindow all true and pointer restoration same=true. The remote
GUI target's stdout was not captured, so those local state/restoration log fields
are not generalized to the remote case; its independent pixel change and normal
controlled mouseMove path are recorded separately. Private pointer restoration
is scoped with RAII. Pressed images use setDown for state rendering, not a claim
of real mouse-button input; pagination click behavior is covered by the original
formal cases. Windows visual evidence does not substitute for unverified Mac
hover rendering.

## Actual Windows App and limits

The actual normal executable is190974464B, SHA256
d949edc6b04d7e6ff992a980fb5b6c64847766e6eaf4f64a3f559315e9410b7a.
Root checked the new tooltip marker and all six complete Skill source bodies in
that binary, with all three product inputs equal to Main and the normal lane.
A fresh owned staging/profile smoke with System32-only PATH and package Qt
modules exited0 in1.712s, actual PID72408 and executable path/hash checked.
It exits at login before account/model bootstrap. This startup check is distinct
from the owned component previews.

No real provider/backend/account/history operation, user App replacement, device
action or public release was part of this styling work. The completed iOS239
installation window remains closed; its installed inputs are unchanged by these
Desktop-only sources. Existing unrelated workspace changes remain preserved.
