# Mobile tool card appearance alignment

The user requested that iOS/Android tool cards match the lighter desktop style.
This is presentation only: original grouping/part identities, tool states,
detail loading, approvals, cancellation and execution paths remain authoritative.

## Android verified portion

Only AIAssistantPanel.java presentation changed. Each existing tool summary and
its detail/loading views is wrapped in a theme-aware white/dark rounded panel
with a thin border. Status text is painted as a colored rounded badge using a
ReplacementSpan; the underlying text and group content descriptions stay intact.
The original disclosure glyph gets a relative size span and a44dp minimum target.
Details keep selectable original text and monospaced type, with a soft blue
background and readable detail typography. Delivered media/files and ordinary
message views do not enter the new tool-card style; no repeated media-output
parsing was added to the update path.

Final Android style source SHA256:
43352edca858ec7c8db67faae7d64228bd0d432f6a8e50f764dfa50285c5726a.
Normal Gradle offline debug Java compilation passed. Four existing test classes
passed52 cases: tool grouping/status, tool-detail paging/identity, file delivery
and the real View session drawer. An external owned visual probe also passed,
using the same production AIAssistantPanel with a fake controller, two synthetic
completed/error records and no network/command execution. It opens both summaries,
reads original multiline/Unicode detail text and verifies source JSON was not
changed. Actual light/dark PNGs were generated using Robolectric4.12.2/API34
native graphics on Windows, then viewed. This is real View rendering under that
test framework, not a claim that a new APK ran on an emulator or physical phone.

The first probe failed before rendering because its private Android resource
qualifier order was invalid. Its original report/log is retained; only the
private probe was corrected. The final Gradle invocation exited0 in25s with
all53 selected checks passing. No production test source or build configuration
was added just to generate screenshots. Private fixture/init script, raw logs,
JUnit reports, source hashes and images are under
.cache/mobile-tool-cards-20261130. The existing user's device and emulator were
queried read-only; neither received an installation from this styling check.

## iOS work and delivery boundary

The Mac collaborator separately owns a single AIAssistantView.swift style delta.
Normal Release Swift compilation/linking has passed; actual isolated Simulator
visual/interaction verification and final source binding are recorded separately
when complete. That work does not modify a user's installed iPhone App. The
published4.0.4 Release and versions remain unchanged. Recurring-task management
is a later, independent feature; it is not included in the Android card source
hash or these original rendering/test results.
