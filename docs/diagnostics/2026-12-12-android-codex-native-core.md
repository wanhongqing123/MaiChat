# Android Codex native Core checkpoint

This is real Android native execution evidence, **not** completed Android App,
Creator UI or14-tool platform integration. Desktop5.0.10 remains frozen and
published from its original source/pin; these mobile fixes do not replace any
public desktop attachment.

## Targets, source and actual device

Rust1.99.1, NDK27.3.13750724, API26, optimized release, offline/locked. Both
existing product ABIs were compiled using the established Cargo/NDK caches.
Device `89VCD65LEYTGROW8` / PKD130 reports API35,4KB kernel pages and both
arm64-v8a/armeabi-v7a. No normal App was installed, started, stopped or replaced;
the controls run only in owned `/data/local/tmp/maichat-codex-20261212/` dirs.

The arm64 original SDK source `ef8e9266a` compiled after supplying the existing
same-ABI OpenSSL input; no new library was added. The base ELF had4KB segments,
so final cdylib linking uses both max/common-page-size16384. Native4KB device
execution is separate from checking16KB ELF alignment; a16KB device run is not
claimed. Final stripped arm64 library138708976B,
SHA256 `8eb5c84c261990a917835666eab8bab7da5e18fe09c7b38fa9404b435fe43eb3`.

ARM32 initially failed on libc/rustix mode widths and then a pagable footprint
assertion. Narrow corrections use existing `rustix::fs::FileType` in the
no-follow Unix code, retaining link rejection, and an exact10-word size check
for Android ARM32 while retaining all other target assertions. The directory
source checksum for the patched pagable file is updated; Cargo.lock package
identities/checksums and dependency versions are unchanged. No data structure,
serialized format, Native ABI or paging algorithm is replaced.

The corrected candidate compiled0 in513.06s. Its receipt explicitly identifies
base `ef8e9266a` plus the three exact dirty file hashes; it is not called a clean
ef8 build. Those Rust inputs match the separately committed SDK fixes based on
`caf201ef3` (caf201 changes only the portable C++ resolver surface). Final
ARM32 library92091952B, SHA256
`262e1c04f6c622b3977cb4dfec48196085b3ed466b1a96c2c0ef37819a9f6a82`.
Both have four16KB LOAD segments and only libdl/libm/libc imports. Strip preserves
the exact dynamic exports; six Native ABI functions and the existing bzip2 C
callback remain, plus the existing BLAKE3 C callback on arm64. No SQLite or
OpenSSL symbol is exported. The first over-strict SDK-only whitelist failure
is retained and corrected from the actual existing source declarations.

## Actual runtime controls, each ABI

The device probes link the original public `cpp/Runtime.cpp` and Credentials,
load the real Rust library through its original C ABI and perform:

1. Original bootstrap→ready→shutdown/destroy, with no MaiAgent instance.
2. Original thread start→send→one owned local supplier request→answer/terminal
   event→original stored history→thread close→engine retirement. Generation and
   provider key come from the host callback; the supplier checks the exact model
   and key and confirms the key is absent from the model JSON body.

Each ABI passed both controls over local HTTP and again over local HTTPS using
an owned root CA and a distinct CA:false/serverAuth server leaf. Each model
control made exactly one local request. These are actual device binaries, not
header syntax tests, desktop counts or paid-provider traffic.

Initial HTTPS fixtures served a CA:true self-signed certificate as the server
leaf. They timed out without an HTTP request; original failures and the
diagnostic probe are retained. Rebuilding only the fixture as a proper separate
root/leaf chain made the same native libraries and unchanged successful-model
assertions pass. No Core code, certificate-verification switch or real account
was changed to obtain that result.

Raw source/build/ELF/device receipts and failures are under
`.cache/android-codex-20261212/`, including `arm64-native-device.json`,
`arm64-native-tls-root-leaf.json`, `armv7-native-device.json`,
`armv7-native-tls.json`, native-final manifests and exact candidate deltas.
The first provenance serialization wrote CRLF; a normal follow-up commit
restored byte-stable LF. Its correction does not alter native code or runtime
evidence.

## Android integration still open

The formal common host/C API came in main `fa15c8e70`, SDK `caf201ef3`.
Android consumes it through a JNI-only bridge; the first lifecycle/catalog
instrumented test failed because the bridge class did not exist, then Java
compilation passed after implementation. JNI source passed both target
compilers and the real shared native App target linked both ABIs0. Root's
unrelated paused Skill bytes and timestamp were restored after the normal
canonical-resource build. These checks do not yet establish installed-APK
JNI behavior.

Next gates are actual packaged library/JNI lifecycle, the independent account
tool environment and captured credentials, existing Creator source/UI binding,
all14 original IM/cloud routes, permissions/questions/history/Stop/account
replacement and viewed device UI. There is no claim that these are complete.
