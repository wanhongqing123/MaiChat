# Android clean UI trial and task editor keyboard

## Scope and reproducible expectation

At 2026-12-01 00:29 China time, the Android source was based on `70d152fed1e7512645db31ec423ee6547ff48a33` with the approved visual trial uncommitted. Generated classic presentation resources came from the root writer's shared palette changes. The Android writer changed only `AIAssistantPanel.java`, `AIAssistantActionMenu.java`, `AIAssistantTaskDialog.java` and `AIAssistantTaskDialogTest.java`.

1. Open the creation chat, then More. Expect the static creation title to be absent, session/More controls still named and usable, dynamic context usage retained, compact neutral menu rows and a continuous visible outline during expansion.
2. Open scheduled tasks for the clicked session. Expect title, state and next due time first, divider rows, visible running/awake/online/quota reminder, and full execution conditions under the local execution-help disclosure.
3. Open an editor. Expect the original fields, native date/time pickers and request behavior, a stable four-line instruction area, plain back/close and dark save action. Expand/collapse help without making a gateway request or losing the draft.
4. Focus instruction, show the keyboard, then press Back. Expect keyboard resize, the editor still open, and instruction contents retained.

## Observations and changes

Existing pretrial actual captures in `screenshots/2026-11-30-android-style-presets/classic/` showed a static title, stacked menu labels, a strong popup shadow, long execution prose above the tasks and rounded task cards. The approved reference drawings are design references, not running-app evidence.

The trial removes the Android header's one static visible title (Android had no visible `工作助手` subtitle), keeps accessible control descriptions, uses 14-point menu labels and 12-point secondary values, 44dp menu targets, an 8dp popup elevation and shared compiled contour colors. Expanded groups remain transparent so their child backgrounds cannot cover the shell's vertical outline. The task entry reuses an existing icon column. Task result/error/message metadata remains selectable in the editor. Request creation, paging, revision, byte decoding, CRLF/no-op comparisons, retry ids, owner guards and cancellation code are unchanged.

The task editor initially failed the actual keyboard operation: its keyboard and before-keyboard captures were identical, and Back dismissed the dialog. A narrow failing test proved the window retained `FLAG_ALT_FOCUSABLE_IM` (`131072`) after changing from the non-input list into the editor. Android `AlertDialog` adds this flag when first shown without text inputs. The fix clears this one window flag immediately after `show()` while preserving the existing adjust-resize/initially-hidden settings. The same actual light/dark operation then visibly showed LatinIME; Back hid it while leaving the editor and instruction text present. This fix can be committed independently of the visual trial.

## Verification and artifacts

Normal build and affected regression command, with the ordinary presentation-generation hook enabled:

```powershell
MaiChat/android/MaiChat/gradlew.bat -p MaiChat/android/MaiChat :app:assembleDebug :app:testDebugUnitTest '-Pandroid.injected.build.abi=arm64-v8a' --tests 'com.kongshang.maichat.AIAssistant*Test' --tests 'com.kongshang.maichat.MaiChatStyleResourcesTest' --console plain
```

Final run: build exit 0 in 36s; 35 suites, 293 tests, zero failures/errors/skips. `git diff --check` passed for the four owned Android files. Evidence is under `.maiagent/android-clean-ui-qa/`: `classic-build.log`, `verification.json`, `keyboard-red.log`, `keyboard-red.xml`, `keyboard-green.xml`, `classic-artifact.json` and `classic-source-manifest.json`. The independently applicable two-file keyboard fix is `keyboard-fix-independent.patch`; `git apply --check` passed against copied exact `70d152fe` source files without changing the index.

The normal ARM64 debug APK was `1690754871` bytes with SHA-256 `41566886ab37f23e044c55075b6a93314a96cc6c97dc1bafdb8147ab3c02d523`. The owned `emulator-5582` is x86_64. Actual screenshots therefore use a separately signed host-only package derived from that APK, removing native libraries, signing metadata and bundled local-model assets. This is the established component-rendering route; it is not proof of normal native app startup. The helper uses only owned task receipts and a local denied model endpoint, and invokes no model or paid task.

Both light/dark instrumentation runs returned `INSTRUMENTATION_CODE: -1`. Actual captured and inspected files are in `screenshots/2026-12-01-android-clean-ui/classic/`: chat, draft, collapsed/expanded menu, task list, expanded execution help, editor, editor with keyboard and editor after Back. The emulator's clock is UTC and shows November 30; the host run time above is China time.

The rollback foundation APK `.cache/clean-ui-trial-20261201/rollback/android-presets-foundation.apk` was not overwritten. No physical device, user installation, release/signing configuration, ABI configuration, API, database, native core or media pixel code was changed. Native runtime, normal ARM64 installation and physical-device acceptance remain unverified. Other compiled presets are covered by the shared generator/resource checks; actual Android captures in this trial are classic light/dark.
