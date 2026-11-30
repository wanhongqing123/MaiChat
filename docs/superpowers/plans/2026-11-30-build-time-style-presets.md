# Build-time style presets implementation plan

> **For agentic workers:** Use superpowers:subagent-driven-development for the independent platform adapters. Root integrates and commits on main; preserve existing Qt WIP.

**Goal:** Provide four shared white/gray/black/red styles selected in a configuration file and compiled into Android, iOS and desktop; no runtime settings entry.

**Architecture:** Keep typography.json as the default semantic contract. Add Presentation/appearance.json with schema_version=1, selected_style and four named styles (classic, soft, contrast, redline). A style overrides colors/dark_colors and popup_border_width/popup_radius. The generator validates the complete selected result and emits the same three native token files plus style identity and popup metrics. Default classic preserves current colors and geometry. Invalid configuration fails without partial output. Ordinary platform builds invoke the generator with a platform-specific output to avoid cross-platform build races.

**Tech Stack:** Existing Python standard library generator, Qt/QSS/CMake, Java/Gradle, SwiftUI/Xcode build phases. No new dependencies, ABI changes, signing, deployment or runtime theme editor.

**Repro:** Change selected_style in appearance.json, run an ordinary platform build, then launch an owned test App. Controls, app popups and Markdown use the selected style; original media stays colored. Mobile light/dark preferences remain independent. Restore classic for delivery. Config edits do not change stored preferences, actions, session identity or request behavior.

## Task 1 — shared configuration and generator (Root)

- [ ] Add four clearly different palettes and bounded popup metrics in appearance.json. Classic has no overrides; soft uses gray surfaces/softer contour, contrast uses stronger neutral text/edges, redline uses red popup contour and underlined Markdown links while keeping normal text neutral.
- [ ] Add generator behavior tests before implementation: selecting each preset changes native outputs, classic matches current values, invalid selection/key/color/metric/contrast fails atomically, --check detects stale output, platform-only generation leaves other outputs unchanged.
- [ ] Refactor generator entry to main(); support --style for preview/test only, --platform all/desktop/android/ios and --output-root for isolated verification. Persistent selection comes only from appearance.json. Read/write explicit UTF-8; avoid rewriting identical files.
- [ ] Emit selected style ID/title, popupBorderWidth and popupRadius for each host. Keep all typography/font/spacing preference data intact. Generate defaults and check all outputs.

## Task 2 — desktop consumption and automatic build (Root)

- [ ] Extend UiPalette with semantic resolution for legacy app QSS colors, preserving alpha and avoiding double replacement. Route application widget styles through it; preserve fixed-dark media controls and original raster/video pixels. UiZoom keeps its font/zoom behavior.
- [ ] Consume generated popup metrics and palette in common contour; explicit dark media popups use dark role. Native controls/Markdown share selected data. Source literals retained for classic compatibility must resolve to selected semantic roles at presentation time.
- [ ] Add a CMake generation prerequisite before desktop targets compile. Generate desktop output only, rerun on relevant configuration/script changes without unnecessary rebuilds.
- [ ] Build normal App plus narrow existing UI/Markdown targets. Use private capture-only fixtures for four real style previews; preserve formal tests and force recompilation after restoring any private TU. Restore classic and verify normal App staging/ZIP smoke with isolated paths.

## Task 3 — Android adapter (independent writer)

- [ ] Use selected generated semantic roles for main native surfaces, controls, app dialogs/menus and Markdown. Consume popup metrics; keep explicit fixed-dark media presentation separate. No runtime settings/API/manifest/version/native changes.
- [ ] Wire preBuild to run platform-only generator, with inputs and outputs and a clear Python executable override. Reuse current build environment; no ABI workarounds in product.
- [ ] Run normal ARM64 build/relevant existing tests and owned light/dark component previews for styles; preserve previous full native/emulator limitations. Return exact owned-source list, artifact/source evidence; Root commits.

## Task 4 — iOS adapter and consumers (Mac writer)

- [ ] Consume selected generated popup metrics and semantic roles in AppAppearance and custom sheets/menus. Add a platform-only generation phase to MaiChatCore before Sources; declare input/output paths and use normal Python toolchain.
- [ ] Build normal App/Core with classic and representative alternate presets; inspect actual owned light/dark Markdown, nonempty composer, menu/task borders. Do not touch physical device, user App, signing or Release.
- [ ] Preserve formal test source, distinguish private capture fixtures, restore classic and normal final build. Supply only owned nongenerated source/build project changes and exact proofs, not Root-generated files.

## Task 5 — integration/review/docs (Root)

- [ ] Review specification compliance then code quality. Verify four configs produce distinct host colors with safe text/contour contrast; invalid input cannot silently fall back or partially overwrite outputs.
- [ ] Document exact config edit/build workflow and preset differences. Describe fixed-dark/media/system presentation exceptions accurately; add unreleased changelog and diagnostics with normal-vs-capture and unavailable-device boundaries.
- [ ] Verify generated files/default style, commit and push only owned files, bind final ordinary artifacts and preserve all original WIP.
