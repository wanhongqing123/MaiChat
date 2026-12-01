# Desktop 5.0.1 publication

The user explicitly authorized Windows/macOS GitHub Release publication and selected 5.0.1. Root owns the one Desktop CMake version, notes, common source freeze, Windows artifacts and final GitHub publication. Mac owns its arm64 packaging and may upload only its frozen binary assets to the Root-created draft when delegated. Mobile version metadata and user installations remain outside this desktop release.

- [x] Read current release conventions and live GitHub state: latest v4.0.4, eight assets; no v5.0.1 tag. Preserve existing releases/tags/assets.
- [x] Identify one Desktop version source and prepare specific user-facing notes; do not change iOS/Android versions.
- [x] Commit/push common freeze on main; match both normal build source identities and component trees. Preserve Root dirty Qt and cache overlays before using the existing normal consumer.
- [x] Windows normal Release build/deploy, focused affected suites through the official wrapper, runtime/model/skill/resource gates. Preserve offscreen failures separately from passing native Windows/Fusion evidence.
- [x] Use fresh contained output directories; produce ZIP/NSIS Setup, extract actual archives and installer payload without executing the installer, verify inventories/dependency closure. Run stage/ZIP/installer bare-PATH smokes with fresh owned profiles.
- [x] Mac same-source normal Release build, focused tests, App/DMG/ZIP runtime and strict signing checks, isolated smokes; report arm64/14.4/ad-hoc/non-notarized boundaries truthfully.
- [x] Freeze two platform manifests/checksums and eight asset names/sizes/SHA256 values. Root created annotated final tag5ec/draft464184940 and verified remote digests plus actually downloaded metadata/Mac binaries. Mac upload transport failed; Root restored original Mac archives byte-exact from verified baselines/forward deltas and uploaded them without repackaging/resigning.
- [x] Publish normal latest release; verify anonymous public release/latest, peeled tag, all eight asset downloads, four metadata bodies and unchanged20 older public releases/prior tag objects. User notified with the public link and signing/platform limitations.

Use the existing authenticated gh workflow because the GitHub connector has no Release creation/upload/publication interface. No model requests, user database reads, installer execution or existing desktop App replacement is required. iOS979 remains a separately preserved candidate awaiting its disconnected phone, without blocking desktop preparation.

The initial 4e8040fc candidate passed the Windows normal build (585.981s) and native Main suite (194 passed/2 skipped); Mac package/runtime gates passed, with its two offscreen tray failures passing on the same formal binary under Cocoa. Native navigation inspection then exposed an actual product purple SVG fill and a fixture-only native-radio blue color because the formal Main entry omitted UiPalette::apply. The SVG plus the test bootstrap are corrected narrowly; the existing binding slot gained an actual raster gray-ink check (old resource RED, fixed resource GREEN). Keep all initial packages/evidence separately.

Root had created its own empty draft 464184940 and annotated v5.0.1 at the initial candidate. It remains unpublished with no assets. After final validation, update only this new unpublished tag with an exact old-object lease and update the same draft target to the corrected freeze. Preserve every prior public tag/release. No initial-candidate binary may be uploaded or relabeled as final.
