# Follow-up page UI corrections

**Goal:** Apply the user's confirmed small corrections after the841 physical-device trial, preserving the accepted appearance elsewhere and a rollback to841.

**Repro and expected:** In iOS cloud root, remove the static 我的云盘 title while retaining inline child-folder navigation. Quota/upload progress and related actions use a small amount of pale blue on white/gray cards; values and actual upload behavior stay unchanged. Successful outgoing message receipts use a dedicated light-green role; pending/failed and generic success remain unchanged. Contacts show flat avatar/name rows with fine separators instead of enclosing cards, preserving ordering/groups/relationships. The IM composer plus panel alone uses light icon tiles, without adding new functions or changing the AI panel default. The contact-profile send-message label uses onAccent on its filled button so it remains visible.

**Ownership:** Root owns shared JSON/generator outputs and Android/Qt sent-receipt adapters. Mac writer owns four iOS product files: MaiCloudDriveView.swift, AppAppearance.swift, ChatView.swift, ContactsView.swift. No unrelated page, API, model, schema, version, signing-team or permissions edits.

- [x] Verify original cloud/contact/profile/IM reference images and exact user feedback. Do not infer new navigation, sorting/index features or payment functions from reference applications.
- [x] Add messageSent/cloudAction/cloudProgress as dedicated semantic roles; leave existing accent/success unchanged; generate and run existing generator tests.
- [x] Bind Android sent-only adapter with normal ARM64 build and focused existing resource/outgoing/delivery regressions; preserve native-runtime boundary.
- [x] Bind Qt sent-receipt color, preserve glyph/status logic, run normal App and existing sent-message rendering slot.
- [x] Consume iOS four-file source with before/post manifest; review caller-specific icon tiles, unchanged handlers, flat row semantics and dynamic button contrast.
- [x] Build normal iOS App and relevant existing cloud/contact/IM regressions. Inspect owned light Cloud/status and ordinary light/dark contact/profile evidence; record dark Cloud progress and IM icon-tile captures as unverified after the private driver failed, without expanding fixtures or relaxing assertions.
- [x] Preserve signed841 device package as direct rollback in addition to old239; Mac rechecked strict0 and executable SHA6338cb66.
- [x] Commit/push exact source independently: df86ccb3bc733a0a2414b5b04ac6bbb4e56218fb. Mac matched all nine consumed Git blobs and started an ordinary same-source device Release build.
- [x] Finish signed candidate; user directly replied “继续” to Mac after the package-ready/upload-window question. Same-bundle installation and launch succeeded, PID13943 survived two observations. No transfer controls, database access, uninstall or container clear. Record physical UI interaction as unverified this round; retain both rollback packages.
