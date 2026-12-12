# Desktop release and Android Codex implementation plan

**Goal:** Produce one new desktop release from a frozen source, and integrate
the in-process Codex backend plus the same 14 approved tools on Android.

**Architecture:** Desktop packages share one exact source commit and existing
native build caches. Android adapts the common portable mobile host through
JNI; it does not implement a second Agent runtime, credential cache or tool
service. Existing MaiChat login/model routes and IM/cloud implementations keep
authority. Mac owns the common MobileCodex host/tool extraction and iOS;
Windows owns Android target evidence, JNI/Gradle/platform callbacks and Android
UI/acceptance. Do not edit the common host or Codex Core concurrently.

**Tech stack:** Existing C++17 runtime and C ABI, Rust 1.99.1, Android NDK
27.3.13750724/API26, Java11/Gradle, existing Qt desktop release scripts.
No new dependencies, branches, user App changes or peer IM messages.

## Desktop sequence

- [x] Consume `3bf180db`, independently verify Windows, and include queued-UI
  cancellation fix `a71d87f1f` (final evidence `cc01f7283`).
- [x] Read existing release scripts and verify public latest is 5.0.9.
- [ ] Change only the desktop version line to 5.0.10 and maintain desktop
  changelog/release notes. Commit this version source as the frozen build input.
- [ ] Build normal Release/OFFOFF from that exact input using
  `.cache/r311/build-msvc`; preserve the CodexAgent exact gitlink. Verify App,
  native DLL/helper and notice inputs; no private Skill WIP may enter a package.
- [ ] Produce fresh Setup and ZIP using the original packaging scripts; verify
  payload equality, resource/version identity, original OCR/media runtime and
  bare-PATH smoke from staging and actual ZIP extraction. Do not execute Setup.
- [ ] Snapshot existing 5.0.9 release/tag/assets. Create at most one new 5.0.10
  draft with the frozen target and no conflicting tag. Upload exact original
  files only; after every upload independently compare state, bytes and digest.
- [ ] Consume Mac original DMG/manifest/SUMS metadata for the same frozen
  source, verify the final release asset set and preserve old assets. Publication
  follows the established user-authorized release boundary; no old-version
  asset is overwritten. Retain explicit platform GUI/signature limits.

## Android sequence

- [x] Inspect existing Android ABI/API and mobile adapter. Current app declares
  arm64-v8a and armeabi-v7a, API26, existing device attached; no emulator listed.
- [ ] Install pinned Rust standard target components, then compile the original
  fixed module for aarch64-linux-android with the existing NDK. Capture actual
  compiler/platform failures before changing any Core source. Reuse one target
  cache, offline/locked, and no background QWidget/platform UI creation.
- [ ] Validate armeabi-v7a through the corresponding original target rather
  than silently omitting a declared product ABI. If Core lacks an Android
  primitive, record exact diagnostics and smallest boundary; do not introduce
  an app-server or pretend desktop execution/sandbox support exists on mobile.
- [ ] Once the common mobile host has a formal C ABI, add only Android adapter
  files: `app/src/main/cpp/MaiCodexAgentJni.cpp`, its CMake registration and
  Gradle native packaging, plus `assistant/com/kongshang/maichat` Java callbacks.
  Keep handles owned per account, JNI global refs through accepted async work,
  bounded delivery, explicit close/reopen generations and cancellation.
- [ ] Adapt current account key acquire/refresh and eight-model catalog. Never
  pass login tokens as supplier keys; never read Codex login files/environment.
- [ ] Feed Codex sessions and messages into the existing Creator UI/session
  presentation. Reuse current drafts/selection/history/tool disclosure and
  original IM/cloud platform callbacks; expose only the approved 14 tools.
- [ ] Add owned local-supplier tests: send/stream/Stop, 401 host refresh,
  account switch and stale callback rejection, catalog/resume/history,
  permission/question handles and all 14 tool routes. Assert no write before
  approval, canceled queued work does not execute, upload acceptance is not
  completion, and self/Codex share the same tool state.
- [ ] Reuse existing Gradle/NDK outputs for normal APK build. Run owned isolated
  package/instrumentation first; view screenshots/recording and inspect input,
  navigation, switching sessions, keyboard/background and error recovery.
  Normal-device data-preserving update requires its existing authorization and
  exact App identity; never stop/replace an unrelated active user program.
- [ ] Record source, native ABI/hash, APK identity, actual package/process and
  device/emulator results. Do not count syntax-only or desktop tests as mobile
  acceptance. Only claim completed platform paths that actually ran.

## Protected and unresolved boundaries

Root Skill/Qt and unrelated untracked work remain untouched. iOS and common
MobileCodex implementation stay with Mac; Android consumes their formal public
contract. No messages are sent to `mac-maichat` under the user's standing ban.
The desktop release may complete while mobile integration remains in progress;
neither marks overall IM/Creator stutter or real paid-provider testing complete.
