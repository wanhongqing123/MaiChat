# Android iOS UI parity implementation plan

**Goal:** Align Android's ordinary main pages with installed iOS254 and verify the actual runtime.

**Architecture:** Keep existing activities, controllers and route handlers. Change only local page surfaces, row geometry and composer presentation; preserve global popup roles. Keep the user's existing playback candidate and record exact input hashes; exclude unfinished shared Skill text from the native package.

**Tech Stack:** Existing Java Android Views, vector drawables, Gradle/NDK, owned instrumentation and actual ARM64 App.

- [x] Verify owned iOS reference manifest and inspect light/dark/source mappings; read device fontScale/density without changing them (1.0, 320dpi).
- [ ] MainActivity: plain44dp navigation controls,54dp list header; light settings groups/profile padding and icon columns; flat contact rows/profile; neutral transcript separators/timestamps; outlined composer and available attachment action; remove stale diagnostics More only.
- [ ] MaiIMAttachmentPanel: white adaptive up-to64dp tiles, gray28dp glyphs, original callbacks and enabled semantics.
- [ ] MaiCloudColors/MaiCloudDriveDialog: neutral page and scoped emphasized quota wash, preserve card/action roles and networking.
- [ ] Add scoped settings vectors; increment Android metadata for the new UI candidate.
- [ ] Use existing owned navigation/settings/composer/Cloud checks, plus meaningful draft/attachment/no-More regression. Preserve initial failures and do not mirror style constants as unit tests.
- [ ] Build and inspect same-page light/dark normal-product widgets with owned data. Review captures against iOS; correct visible gaps before physical delivery.
- [ ] Verify full APK signature/ABI/resources and source-input binding; preserve existing phone data and prior APK; update physical App and check actual version/hash/process/visuals.
- [ ] Commit only the reviewed UI delta and diagnostics. Preserve the preexisting playback/Skill/Qt work and original video test outcomes.
