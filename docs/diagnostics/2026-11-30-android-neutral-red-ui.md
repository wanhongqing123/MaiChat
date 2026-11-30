# Android neutral/red host UI verification - 2026-11-30

Scope: Android host presentation only. Source base `235cb0cbcb1e40bb5b3e281372f0f59a313b7d7d` plus the current uncommitted shared palette and Android patch. The Android writer did not edit generated tokens, native/Core sources, build configuration, versions, permissions or dependencies.

## Reproducible operation and expected result

Open the normal Android application, visit Messages / Cloud / Assistant / Contacts / Profile, open an assistant action menu and scheduled tasks, and preview Markdown from the existing IM/assistant document entry points. Repeat in light and dark appearances. Normal actions and text use black/white; surfaces and selection use neutral gray; destructive actions/errors use red. Links remain identifiable and clickable; document selection, copy and code/table scrolling retain their existing behavior. App-owned popups/dialogs have an approximately 1.5dp visible contour distinct from list separators. User media, remote-desktop pixels, PDF/image content and intrinsic artwork keep their original colors.

## Changes

- MaiChatTheme adopts the generated semantic action, danger, success, selection, control-border and popup-border roles. All production BLUE/GREEN/NAV color references move to their semantic meanings.
- Login/verification, navigation, IM bindings, contacts/presence, settings, cloud, assistant/tool status, remote/media chrome and generated placeholders use the neutral/red families.
- Native themes explicitly set control, selection, link and button-normal colors, including native AlertDialog themes. Custom dialog/sheet shells share a high-contrast 1.5dp outline. Cloud's embedded page remains a normal tab; its modal presentation receives the shared shell.
- The assistant menu uses an opaque neutral panel. Its former decor screenshot/blur chain was removed, avoiding color bleed and unnecessary private-window sampling. Popup ownership, positioning and the same expandable container remain intact. Existing effect tests now describe the new opaque contract.
- Markdown links are underlined; task markers use explicit semantic colors rather than Markwon's application-context green default. Existing Android code rendering is plain monospace rather than a rainbow syntax-highlighting engine; it retains neutral code/background colors and typography.

## Build and tests

Use the already installed JDK 17 and Git Bash on PATH (the Android Studio JDK 21 initially failed AGP 7.4.2's jlink transform):

```powershell
$env:JAVA_HOME = 'C:/Users/18034/.jdks/jbr-17.0.14'
$env:ANDROID_HOME = 'C:/Users/18034/AppData/Local/Android/Sdk'
$env:PATH = 'C:/Program Files/Git/bin;C:/Program Files/Git/usr/bin;' + $env:PATH
./gradlew.bat :app:assembleDebug :app:testDebugUnitTest '-Pandroid.injected.build.abi=arm64-v8a' --tests 'com.kongshang.maichat.Markdown*' --tests 'com.kongshang.maichat.AIAssistant*' --tests 'com.kongshang.maichat.MaiCloudDrive*' --console plain
```

Result: BUILD SUCCESSFUL in 49s, 46 tasks; 328 existing tests across 42 suites, zero failures/errors. The original Markdown/Assistant selection yielded 299 tests; the final cloud modal change also ran 29 existing cloud tests. `git diff --check -- MaiChat/android` passed. Source literal inspection found no remaining chromatic host RGB design colors.

The full two-ABI build attempt first failed in the existing armeabi-v7a FFmpeg Bash command; the normal ARM64 consumer build succeeded without changing product build configuration. This is an ARM64 debug artifact, not full multi-ABI release validation.

Fresh normal consumer artifact (IDE ABI injection writes under `intermediates`, while `outputs/apk/debug` contains an old November 17 APK):

- Path: `MaiChat/android/MaiChat/app/build/intermediates/apk/debug/app-debug.apk`
- Size: 1691168158 bytes
- SHA256: `285f82f78d634e5cbfd956544608bd45d2f7ead2ed250f9f81086ab79d1688cc`
- Package: `com.kongshang.maichat`, existing version code/name and debug signature. The injected IDE artifact is testOnly.

Private provenance, exact main Java/XML source hashes and the 61-file writer manifest are in `.maiagent/android-neutral-qa/provenance.json`, `source-manifest.json` and `owned-source-files.txt`. These are private QA records, not product assets.

## Review corrections and additional checks

The independent spec review found presentation regressions that were corrected before final verification:

- The assistant's nonempty-draft send glyph now uses ON_ACCENT against its filled ACCENT circle. Both light and dark real host screenshots show the enabled arrow clearly.
- Video-circle filters now retain selected flags/descriptions/actions while adding a neutral filled contour and semibold label. Selection remains visible without relying on hue. Actual discover/mine/blocked switches were captured in both appearances.
- The video speech caption uses intentional #262626 media-overlay fill with white text in both appearances (about 15.13:1 contrast). The remote notice also uses inverse ON_ACCENT ink on its danger fill. An audit of filled host actions verified the remaining ACCENT/DANGER buttons, login actions, group/IM send controls, retry actions, cloud primary actions and music toggle use inverse ink.
- The voice transcription card and Add Contact modal use the visible popup contour. The desktop-login approval status/navigation icon flags follow dark appearance, avoiding dark icons on a dark surface.
- ON_ACCENT now reads the regenerated shared role directly (white in light appearance, #171717 in dark appearance).

The final normal ARM64 build and original 328-test selection passed after these changes (`.maiagent/android-neutral-review-build.log`, 49s). An additional focused run of the existing VoiceTranscriptionOverlayTest passed in 19s: 3 tests, zero failures/errors (`.maiagent/android-neutral-voice-tests.log`). No new implementation-mirror tests were added.

The final quality review additionally found the video speed selector could merge into dark footage. Its existing speedChoices background now uses the shared bordered helper with opaque #111111 fill, POPUP_BORDER and a 1.5dp contour. White labels, rate choices, toggle and command actions are unchanged. A fresh normal ARM64 incremental build plus the existing MaiVideoPreviewDialogTest passed in 20s (6 tests, zero failures/errors). This final step did not repeat the unrelated 328-test selection. Command:

```powershell
./gradlew.bat :app:assembleDebug :app:testDebugUnitTest '-Pandroid.injected.build.abi=arm64-v8a' --tests 'com.kongshang.maichat.MaiVideoPreviewDialogTest' --console plain
```

The recorded latest artifact/hash includes this speed-selector correction. The private host-only package and the 16 applicable host captures were rebuilt/refreshed from this exact latest APK. Actual speed-selector UI pixels are not claimed: MaiFfplayVideoView loads maichat_agent in its static initializer before constructing its chrome, so the available x86 emulator cannot instantiate that view without JNI. No stub JNI or product-bootstrap workaround was added; this media-control change has source/build review and related preview-window tests, while actual playback/speed-menu acceptance remains an explicit native-device boundary.

## Actual rendering evidence and limits

Created a fresh owned API29 x86_64 AVD `MaiChatNeutralRed20261130` at `emulator-5582`, using the installed system image. Existing `emulator-5580` and physical PKD130 were only inventoried; their apps, processes and data were not replaced or restarted.

The normal APK ships ARM native libraries, while the available emulator supports x86/x86_64. For host-only visual evidence, a private copy of the fresh normal APK omits JNI and bundled model payloads, and a private instrumentation APK launches the existing debug Markdown/assistant hosts with owned in-memory fixtures. No model request, native tool or paid task runs. The video-circle screenshots exercise actual filter switches in the native-unavailable/error presentation; they do not verify authenticated feed retrieval or playback. Scheduled-task UI uses its existing fake-gateway constructor and owned receipts. These QA adaptations are outside tracked product source. The full main Activity cannot start in this stripped host because MaiAndroidNetworkRouter requires libmaichat_agent.so; no business bootstrap was changed to conceal that boundary.

Both light and dark instrumentation runs returned RESULT_OK. Visually inspected the actual 1080x1920 captures for text, task markers, tables/code, the assistant composer, native tasks modal and action-menu contour. Screenshots are under `screenshots/2026-11-30-android-neutral-red/`:

- `light-markdown.png`, `dark-markdown.png`
- `light-assistant.png`, `dark-assistant.png`
- `light-menu.png`, `dark-menu.png`
- `light-tasks.png`, `dark-tasks.png`
- `light-assistant-draft.png`, `dark-assistant-draft.png`
- `{light,dark}-video-filter-{discover,mine,blocked}.png`

The original private captures under `.maiagent/android-neutral-qa/captures/` include early stale-APK/obsolete render attempts and are intentionally excluded from delivery evidence. Only the named screenshots directory is the final set.

Pixel inspection of the content-free owned fixtures helped find two hidden design defaults: Markwon green task markers and Material's slightly tinted gray button fills. The corrected final fixtures contain only neutral or red-family pixels; this observation is supplementary and is not a rule to reject antialiasing, emoji or original user artwork.

Not accepted as tested: full main-tabs/IM navigation on a normal native Android runtime, real account conversations, physical-device installation, camera/remote/media native execution, paid model requests, or full release/multi-ABI deployment. Existing interaction tests are supplementary; this report does not claim full mobile device acceptance.

## Intentional color/content exceptions

Original photographs, decoded image/video frames, remote-screen content, PDF pages/thumbnails, QR data pixels, existing chibi/avatar raster atlas artwork, emoji, launcher imagery and user-supplied attachment bytes remain untouched. MobileImageVision's pixel-processing math is content behavior, not chrome. Media overlays and generated avatar/audio/video placeholders were explicitly neutralized without filtering these source pixels. Native OS permission dialogs and pickers remain OS-owned.
