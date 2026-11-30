# Android build-time style presets verification — 2026-11-30

Scope: Android host presentation and normal Gradle generation prerequisite. Source base `90aa4a3ca19d39dadac81e93b13c7589fa4b8583` plus the shared generator/configuration and Android adapter patch. The adapter does not change native code, ABIs, dependencies, business bootstrap, manifest, versions, signing or stored preferences.

## Reproduction and expected result

Edit `MaiChat/Presentation/appearance.json` → `selected_style` to `classic`, `soft`, `contrast` or `redline`, run the ordinary Android build, and launch an owned test installation. Main surfaces, custom controls, native dialogs/menus and Markdown resolve the selected compiled palette. The existing mobile light/dark preference remains independent. No runtime style editor is added. User media pixels and explicitly dark player/voice chrome retain their content behavior.

## Adapter changes

- `preBuild` depends on `generateMaiChatPresentation`. Inputs are the generator and both shared JSON contracts; outputs are Android Java tokens and light/dark resource XML. Generation uses `--platform android`, with the existing `-PmaichatPythonExecutable` / `PYTHON` override. Resource and Java compilation consume the same selected data.
- Native themes use generated color resources in their wrapped light/dark configuration. Native popup drawable uses generated contour color, radius and width. Classic retains its existing native button fills through the generated `button_normal` resource.
- Custom dialog/menu shells consume the same metrics. Each legacy corner radius scales by `popup_radius / 16`; nominal shared contour width is multiplied by `0.75` to preserve Android's existing 1.5dp classic contour. Control bounds, padding, gestures and actions are unchanged.
- Fixed-dark voice and player speed shells resolve the generated dark popup contour in either app appearance. Original photos, video frames, remote screens, PDF pages and raster artwork are not recolored.
- Assistant separators and Markdown quotation edges use their semantic palette roles. Markdown links remain underlined. A scan found no class-initializer color aliases outside `MaiChatTheme`; its mutable aliases already refresh inside `configure`.

## Test evidence

The new `MaiChatStyleResourcesTest` exercises native app/dialog background, primary/link/selection colors and actual Canvas-rendered native popup borders in both appearances. With redline generated before the native resource migration, both tests failed on the obsolete native link colors. After the migration they passed.

Redline focused regression: 31 tests across 7 suites, zero failures/errors: native style resources (2), assistant menu surface (3), scheduled tasks (7), Markdown renderer/preview (10), video preview window (6), voice overlay (3). The menu outline assertion now follows the compiled corner metric. Other style capture builds run the native resource and menu tests (5 tests). Private logs: `.maiagent/android-style-redline-green-final.log` and `.maiagent/android-style-qa/<style>-build.log`.

Capture builds deliberately generate `--style <preset> --platform android` and exclude the normal generation task so the unchanged persistent configuration cannot overwrite the preview preset. This override is private QA only; the normal build always reads `selected_style`. Final ordinary classic build evidence is recorded below after restoring the generated default.

## Actual rendering and boundaries

The existing owned API29 x86_64 AVD `MaiChatNeutralRed20261130`, serial `emulator-5582`, renders the existing debug Markdown and assistant component hosts. Other emulator `5580` and the attached physical device are inventoried only; their applications, data and processes are untouched.

Each host-only QA package is derived from that style's fresh normal ARM64 APK, omitting JNI and bundled local-model payloads. Private instrumentation supplies owned in-memory content and the existing scheduled-task fake gateway; it makes no model/tool request. Source hashes and original normal-APK hashes are preserved in `.maiagent/android-style-qa/<style>-source-manifest.json` and `<style>-artifact.json`. The private adaptation is outside tracked product sources.

Screenshots: `screenshots/2026-11-30-android-style-presets/<style>/`, light/dark Markdown, assistant, nonempty draft, menu, native tasks modal and video-filter states. Preview instrumentation receipts are saved beside the manifests.

These captures verify host components, including native resource resolution. They do not verify full main-tab/IM flows or account conversations, normal native execution on this x86 emulator, physical-device installation, media playback/speed-menu pixels, full multi-ABI release, signing or deployment. The normal ARM64 artifact includes JNI; the stripped host package cannot start the production main Activity because its network router requires JNI. No bootstrap or JNI stub conceals that limitation. Video filter previews exercise the native-unavailable state rather than real feed playback.

## Final ordinary build and artifact

Final command (JBR17 `C:/Users/18034/.jdks/jbr-17.0.14`, Android SDK and Git Bash on PATH):

```powershell
./gradlew.bat :app:assembleDebug :app:testDebugUnitTest '-Pandroid.injected.build.abi=arm64-v8a' --tests 'com.kongshang.maichat.MaiChatStyleResourcesTest' --tests 'com.kongshang.maichat.Markdown*' --tests 'com.kongshang.maichat.AIAssistant*' --tests 'com.kongshang.maichat.MaiCloudDrive*' --tests 'com.kongshang.maichat.MaiVideoPreviewDialogTest' --tests 'com.kongshang.maichat.VoiceTranscriptionOverlayTest' --console plain
```

The unmodified normal generation task ran and reported `Presentation style: classic (android); generated`. BUILD SUCCESSFUL in 39s, 47 tasks. XML reports contain 339 tests across 45 suites, zero failures/errors/skips. The existing invalid-image fixtures emitted two image-decoder `incomplete input` messages; they are not test failures. `generate-typography.py --platform android --check` and `git diff --check -- MaiChat/android` also pass. Source selection and all Android outputs are restored to classic.

Normal ARM64 debug artifact: `MaiChat/android/MaiChat/app/build/intermediates/apk/debug/app-debug.apk`, 1690754064 bytes, SHA256 `d5e03a182033e093700d7203bf7f2d944103c7fcdd755a19c4303bf3901f547a`. It retains the existing package/version/debug signature and normal JNI/model assets. This is ARM64 consumer validation using the existing IDE ABI injection, not a complete two-ABI release build; previous full-build limitations remain documented in `2026-11-30-android-neutral-red-ui.md`.

All four styles returned successful light/dark instrumentation receipts and have 16 captures each (64 total). Personally inspected all 32 primary Markdown/menu/native-task/nonempty-composer frames; link underlines, styled contour/corner differences and enabled send glyph remain readable. Original formal test sources were never replaced with capture fixtures. The installed classic host package was pulled back from the owned AVD to verify its hash; instrumentation finishes its host process, so no production main process is claimed running. Private final hashes/test totals and the exact 13 owned nongenerated source/test/doc paths are in `.maiagent/android-style-qa/final-verification.json` and `owned-source-files.txt`.
