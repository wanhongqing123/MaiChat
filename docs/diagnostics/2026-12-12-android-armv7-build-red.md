# Android ARM32 native compilation: POSIX file-mode widths

## Actual failure

2026-12-12, Rust1.99.1, NDK27.3.13750724/API26, target
`armv7-linux-androideabi`, exact CodexAgent
`ef8e9266a6f3aa1a9aec98bea436a08d31b85531`. Offline/locked optimized cdylib
build failed101 after830.04s, using the existing correct-ABI OpenSSL archives
(ELF machine40), not a missing target or library. Full input/error receipt:
`.cache/android-codex-20261212/armv7-openssl-cache-ef8.{json,log}`.

There are14 E0308/E0277 diagnostics for seven expressions in
`codex-rs/exec-server/src/no_follow/unix.rs`:

- `file_metadata`, lines323/324/331/332: `Stat.st_mode` is `u32`, while
  `libc::S_IFMT`, `S_IFLNK`, `S_IFDIR`, `S_IFREG` are `u16` on this target.
- `remove`, lines416/417/423: the same mismatch affects masking, link rejection
  and selection of the existing `AtFlags::REMOVEDIR` flag.

This is compile-time integer-width disagreement. It is not evidence of a bad
permission grant, file following, storage corruption or a failure on the
already-running arm64 target. The product's declared armeabi-v7a ABI is not
silently removed.

## Narrow Android-owned correction scope

The correction is restricted to this one no-follow Unix file, outside the
common mobile host, Native API/SDK wrapper and iOS integration changes. Normalize
both metadata mode and libc constants to `u32` losslessly, e.g.:

```rust
let kind = u32::from(metadata.st_mode) & u32::from(libc::S_IFMT);
if kind == u32::from(libc::S_IFLNK) {
    // Keep the original symbolic-link rejection unchanged.
}
```

The directory/regular-file comparisons use the same widening. Converting only
constants would break platforms whose metadata mode is16-bit; both sides must
be normalized. There is no narrowing, changed mask, removed link check,
different unlink flag or new traversal policy. The Linux statx branch is not
the failing Android branch.

This record establishes the evidence and exact separate file scope before
editing SDK source. Common MobileCodex/tool-host and Native protocol ownership
remain unchanged. Follow-up must compile the original ARM32 target and verify
existing no-follow behavior; a type-only probe does not replace the module
build or device filesystem checks. No user App or public desktop asset changes
are part of this correction. Desktop5.0.10 remains frozen to its original pin.
