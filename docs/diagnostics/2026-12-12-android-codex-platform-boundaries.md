# Android Codex platform boundaries

## Current evidence

2026-12-12 Windows host; Android NDK 27.3.13750724, minimum API26.
Existing Android product declares `arm64-v8a` and `armeabi-v7a`. Both pinned
Rust 1.99.1 standard target components are installed. The first actual
`aarch64-linux-android` cdylib build of fixed module
`ef8e9266a6f3aa1a9aec98bea436a08d31b85531` failed after 327.42 seconds because
`openssl-sys 0.9.118` had no target OpenSSL directory; this was build-input
configuration, not evidence of an Android Core incompatibility.

The next attempt reuses the existing same-ABI Android OpenSSL archives and
generated headers under the established NDK cache:
`app/.cxx/mobile-agent-adapter/RelWithDebInfo/g3w6fg3k/<abi>/mobile/vendor/openssl-cli-build`.
The driver checks archive ELF machine before reuse, uses target-qualified
OpenSSL static/include paths and the existing vendored public headers. It does
not add a library, download crates, alter Cargo.lock or modify Core. The target
build is still running; no `.so`, JNI link, APK or device acceptance is claimed.
Raw first failure and subsequent build inputs/results are under
`.cache/android-codex-20261212/`.

The Rust final cdylib must be linked and inspected separately for Android's
16KB-compatible ELF layout. The current NDK is r27; Gradle's existing
`ANDROID_SUPPORT_FLEXIBLE_PAGE_SIZES=ON` does not itself configure an unrelated
Cargo invocation. The [NDK build-system guide](https://android.googlesource.com/platform/ndk/+/master/docs/BuildSystemMaintainers.md)
requires the final linker maximum-page-size setting for 64-bit libraries with
this NDK. Apply it to final cdylib linking and inspect `PT_LOAD` alignment;
do not relabel a 4KB baseline as accepted. This is distinct from actual device
page-size testing and ZIP native-library packaging.

## Android-only adaptation scope

The shared `MaiMobileToolHost` state/registry extraction and MobileCodex C ABI
are single-writer common/mobile work. Android changes remain in the Android
JNI/CMake/Gradle, platform callback and existing Java Creator/tool integration.
No second in-process Agent is created to provide tools, and no independent
model loop or app-server is introduced.

Current concrete Android dependencies that must be extracted or adapted:

- `MaiAgentJni.cpp` owns a Java global callback reference through
  `JniHostToolContext`, attaches native threads, copies the result and releases
  the original callback context. The new common account tool host must retain
  this platform callback once and allow both backends to borrow it safely.
- `AIAssistantController.onNativeHostTool` currently injects account identity
  for account/history tools and dispatches some calls to the main thread. Its
  model credential fields and Native MaiAgent lifecycle are not a general
  account-tool service and must not be instantiated just for Codex.
- `MaiChatIMTools.accountScope` and identity checks currently consult
  `AIAssistantController.initializedAccountToolOwner()`; Codex session IDs do
  not become valid merely by being present in JSON. The adapted ordinary tool
  service needs a captured backend-independent live scope, while retaining the
  original account/auth-generation checks and local-history authority.
- `MaiChatIMTools.hostSendMedia`, image workspace projection and
  `MaiCloudDriveAgentTools` upload/download path resolution currently call
  `AIAssistantController.shared(activity)`. These paths must use the original
  call's workspace service. Calling `shared` from a Codex-only path would create
  an unwanted MaiAgent and violate the intended independent account environment.
- `MaiChatAuthClient.shared` already owns login/session generation and the
  ordinary account model-key request. Codex must call this original account
  path with captured owner/generation and fail closed on revoke/refresh error;
  login tokens, auth.json and environment variables are not model-key fallback.
- The existing `MaiChatHostTools` object and cloud transfer state are reused.
  Export only the approved IM query6/send3/cloud5 set to Codex. Existing self
  Agent-only tools and original Codex tools do not become a broader host allowlist.

## Live call and queued UI boundary

An account-global revoke flag alone cannot represent per-call Stop. The
Android platform context must preserve the original live invocation identity
and cancellation through JNI and any queued Java runnable. Only the original
accepted callback can create that scope; model arguments, saved history and
view caches cannot recreate it. Stop/close/revoke retire it before dispatching
further native work, and the actual UI sender checks it again before effects.

This requirement comes from an actual Windows RED/GREEN, not a hypothetical
permission expansion: original queued send/reply reached the sender after Stop
or revoke in four negative controls, fixed by `a71d87f1f`. Android must cover
the corresponding queued main-thread case as well as cancellation while
waiting for approval or performing I/O. Keep normal live positive controls.

Acceptance must also cover shared upload state/accepted-versus-complete,
account changes during acquisition, stale callbacks after reopen, real
catalog/resume/history, question/permission handles, actual model configuration,
draft/selection/scroll retention and the existing IM/Creator UI. A target build,
header syntax check or desktop count is not Android product acceptance.

No Android product source has been modified in this initial target/boundary
checkpoint. Normal user App/data and the frozen desktop input remain untouched.
