# Expanded IM tool-run blank region: field controls, not a fix

2026-12-11. User supplied a desktop IM screenshot with a large blank region below an expanded running mixed-tool summary and above its completed file-change member. User confirmed: opening the outer run shows the blank; closing it removes the blank. Field platform/version and whether scrolling repaints content were requested and are still unconfirmed at this record. No actual field App was controlled or read.

This is a separate symptom from the previously fixed late-SQLite-page missing-widget issue and from the worker-admission fix81b2. Do not call it solved from those earlier results.

## Actual owned Windows observations

Reused normal Release/OFF/OFF consumer/build, base81b2d5d0. Only a diagnostic MainWindowLayoutTest overlay was added in the owned consumer; product source remained unchanged. Used actual MainWindow, LocalMessageDatabase/FakeRemoteIMClient and canonical tool frames/DTOs; no provider/tool execution, real message/account/clipboard or user window.

- Ordinary collapsed runs and large-detail expand/collapse: collapsed row42/group32, residual10px,3/0. Thus ordinary collapse releases its own details on this Windows build.
- First direction fixture observed4 versus expected3 groups in the incoming data; treat this as an ambiguous asynchronous source-order setup failure, not a blank-region RED. It is preserved. The corrected fixture restores a deterministic ordered list of canonical captured DTOs, with incoming/outgoing directions as separate owned history data.
- Exact shape control: completed first run, intervening owned text, mixed second run with one completed fileChange plus two running commandExecution members, long JSON array arguments and output. Expand the running outer run and the inner file detail. Both directions: row2435, heightForWidth2435, card2346, summary bottom42/card top58, gap16px.4/0.
- Preserve inner expansion, close the outer run, switch peer A/B/A, resize narrow→wide while hidden, reopen outer run: both directions still16px;4/0. Body/summary source identities retained.
- Shrink the same expanded member's output through the ordinary shared-row update API, retaining its original long parameter: row2435→1409/card2346→1320, gap still16px in both directions;4/0. No full-row replacement or action rebind used.

Native captures and raw geometry are under `.cache/im-tool-gap-field/` (`mixed`, `retained`, `shrink`, their screenshots and receipts). These are exclusion controls, not a successful reproduction of the user's large gap. No production alignment/spacing/repaint change is justified by them yet.

## Released UI version comparison

Temporarily replaced only the owned consumer's17 desktop source files changed since released5.0.9 baseline4428e451 with those release UI blobs. Kept Core/build base81b2; this is explicitly a released-UI comparison, not an exact full-repository release binary. The same canonical mixed/retained control on Windows passes4/0 and still records16px. Release UI build0; after the comparison all17 files were byte-restored and normal App/test rebuild0. `release-ui-control.json` retains each original raw SHA, restoration and run identity. The generic test wrapper's base HEAD81b2 does not imply its temporary release-UI overlay was clean81b2.

## Current conclusion and next evidence

Confirmed field trigger is outer expansion. Current and released UI-source controls have not reproduced the large gap on Windows. Geometry-only versus missing-paint remains open for the field target. Need its actual platform/version and the result of scrolling while expanded; then capture the specific header, member card, body and row rectangles in that target before changing policy. Do not silently attribute the problem to repaint, outgoing stretch, empty details, a particular OS or local history without a decisive field/target control.

All original probe failures/passes retained. The diagnostic test overlay is not promoted as a regression fix because it currently passes. No product code/version/tag/release artifact, normal installed App or other collaborator state was changed. Small owned source backups, fixture inputs, images and logs are retained specifically for continuing this unresolved field comparison; the consumer is restored to its original test input after probing.

## Latest-main follow-up requested by the user

The user directed testing current main rather than requesting field version information. Pinned actual latest-at-start `ca8419d98fc88854615beaee1113a374d3aaaf7d` and rebuilt normal App/MainWindow/Row targets: exit0,189.572s. This includes the new ordinary IM→neutral protocol→shared Row path; it is not the earlier81b2 UI binary. Later main `7ab395a145904ddd8ae0b07995bfc1bb18b2ca31` has identical MainWindow, Row, GroupWidget, RemoteIMToolCardWidget, MarkdownView and ConversationProtocolPresentation sources by explicit diff.

Latest control adds short/medium/long arguments (repeat1/10/115), each incoming/outgoing; expands the running mixed group with a completed file-change first member, then preserves inner expansion over peer switches/width changes, shrinks its receipt, and exercises a group partially outside the30-row rendered window. In that last case the first file member is materialized and the header moves from its surviving tail member to its true first row. All six data cases plus setup/cleanup pass8/0 (18.790s). Logged summary-to-card gaps remain16px. Only a diagnostic consumer test overlay was added; source content/factory behavior was not patched.

Viewed actual latest native `latest-shots/mixed-incoming-expanded.png` and `partial-incoming-expanded.png`: one mixed running summary, immediately following file-change disclosure and its long JSON parameter. They do not show the user's large blank. Captures are owned widget-render images, not independent proof against every native paint-loss condition or a claim that the field screenshot is resolved. The current latest-main attempt has still not reproduced the field gap; there is no confirmed product fix in this follow-up.
