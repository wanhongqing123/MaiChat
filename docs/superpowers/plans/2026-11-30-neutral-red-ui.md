# Neutral/red UI and Markdown implementation plan

**Goal:** Apply the user's white/gray/red/black visual language to desktop,
iOS and Android application chrome and Markdown while preserving content colors,
navigation, data, actions, accessibility and current light/dark preferences.

**Follow-up constraint:** This is the default visual theme. Future configuration
must use shared semantic roles for application controls, popups and Markdown.
Current JSON configuration is build-time; a runtime editor is not included.
Remaining legacy desktop QSS literals require role mapping before claiming that
all screens can switch themes from configuration alone. Preserve drafts and
session identity when adding that capability.

**Architecture:** Use the existing shared Presentation/typography.json contract
and generator as the authoritative semantic color source. Normal actions/text
use black/white, surfaces/selection/depth use true neutral grays, and danger,
errors and important alerts use red. Platform adapters map native controls and
hard-coded visual styles to those roles. No whole-screen or media color filter.
Photos, video, remote-screen pixels and user artwork keep their original colors.
Syntax highlighting uses grayscale/weight/italics and reserved red accents,
without changing parsing, source text, links, copy, selection or paging.

**Execution:** Root owns shared JSON/generator/generated outputs, desktop source,
integration and all commits/pushes on main. Apply subagent-driven-development for
the independent Android host pass; the connected Mac collaborator owns the
independent iOS host pass and normal Mac/iOS validation. Shared generated outputs
are Root-only. Platform writers do not edit Core/services/version/signing/deploy
or overwrite another writer's files. Review each platform patch and final diff.

- [x] Inventory semantic/theme entry points, native default tints, hard-coded
  host colors, Markdown/code palettes and media/content exceptions.
- [x] Update shared light/dark color data, add neutral action/danger/selection/
  syntax roles and regenerate the existing Swift/Java/C++ constants. Preserve
  typography/spacing/font values and preference keys. Run generator --check.
- [x] Desktop: adopt semantic roles across shared UI, IM, creation center, task
  panels, cloud/contacts/settings, tool/media chrome, auth and native palettes;
  update MarkdownTheme/typography/highlighting. Audit remaining chromatic UI
  literals with documented content/fixture exceptions. Do not modify Qt.
- [x] Android: same semantic palette through MaiChatTheme/native styles and
  rendering hosts, all main tabs/dialogs/assistant/remote/media controls; update
  Markwon styling/highlighting and preserve theme/font/runtime state.
- [x] iOS: same palette through native SwiftUI/UIKit adapters/root tint, all main
  tabs/dialogs/assistant/remote/media controls and Markdown rendering; preserve
  Dynamic Type, light/dark, source/selection and sheet/owner lifecycle.
- [x] Verify ordinary normal consumer builds and relevant existing regression
  cases. For visual-only work avoid implementation-mirror color tests. Check
  semantic data/contrast and generator consistency, then inspect actual owned
  navigation/composer/menus/task/Markdown/table/code/callout/selection captures,
  including mobile light/dark and available device/simulator boundaries.
- [x] Record source/build/artifact/visual evidence and explicit unverified
  platform boundaries in docs/diagnostics; update unreleased changelogs. Preserve
  original WIP and private fixtures. No replacement of user App or public release.
- [x] Read-only review, exact-source checks, commit/push main, bind final normal
  artifacts and report user-visible results without claiming live installs.
