# Owned Android keyboard controls

Use Python 3.11+ and the Android SDK's `adb` and `aapt2` tools.
This is a native View test, not a normal-account or physical-keyboard acceptance
job. It requires an explicitly selected device, the installed isolated debug
product `com.kongshang.maichat.isolated`, and its matching test APK. The normal
product must already be present so its expected APK identity can be checked.

Build both isolated artifacts from reviewed inputs with
`./gradlew -PmaichatIsolatedDebug=true :app:assembleDebug :app:assembleDebugAndroidTest`
(`gradlew.bat` on Windows). Preserve any unrelated product/resource drafts;
this runner does not clean, reset or rewrite the workspace. Freeze the APKs and
their SHA256/build-input receipt before running. Product installation is a
separate owned-device preparation step; this entry installs only the test APK.

Run `python scripts/run-owned-keyboard-controls.py --help` for the required
arguments. Supply exact paths to `adb`, `aapt2`, and the frozen test APK; the
explicit serial/model; SHA256 values for the test input, installed isolated
product, currently installed isolated test, and normal product; and a new output
directory. `absent` is permitted only for a previously absent isolated test APK.

The default `--mode controls` selects exactly six controls:

- passive remeasure preserves the real focused caret/viewport;
- an explicit rectangle request still reveals the actual first line;
- a selection change still reveals the real new range;
- explicitly labeled public Window component dispatch;
- actual `UiAutomation.injectInputEvent` delivery and navigation in an owned
  **non-IME** window;
- descendant accessibility reveal.

Only the non-IME broker case sets `FLAG_ALT_FOCUSABLE_IM` on its own non-editor
test window and restores that bit in `finally`. It does not change the device's
input method or call global touch-mode setters, and keeps the production movement
method. A native key may naturally leave touch mode; that transition is observed.
Actual DOWN/UP receipts, real link selection, focus, source, viewport, <=1 px
comparison, and exactly one superseded callback remain required. Broker injection
never falls back to a Window component call.

`--mode default-ime-diagnostic` selects the separate default-IME diagnostic and
explicitly enables its `runDefaultImeKeyboardDiagnostic=true` gate. It retains
the original hard delivery/navigation assertions and can fail on the recorded
device. Running that diagnostic class without the opt-in visibly skips before
launching an Activity; it is **not** a diagnostic pass. Non-isolated discovery
also skips before opening any test page. Once a case executes, missing delivery
is an assertion failure, never an assumption or swallowed exception.

The runner checks the decoded APK manifest before installation, verifies all
installed product identities before/after, preserves native output and only
pulls reported owned fixture evidence. Success requires the exact six/one case
set with `assertionsPassed=true`; zero execution, Ignore and assumption statuses
are rejected even if JUnit's summary says `OK`. A timeout can stop the isolated
target only after this invocation has started instrumentation.

The two modes have separate receipts. A successful non-IME job does not close
the default-IME boundary or demonstrate physical hardware, the normal chat
page, account/SDK behavior, automatic history or full lifecycle acceptance.
