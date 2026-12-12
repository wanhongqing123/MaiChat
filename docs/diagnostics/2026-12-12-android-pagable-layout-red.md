# Android ARM32: pagable footprint assertion

After the isolated no-follow candidate moved past the original mode-width
errors, the same optimized ARM32 target failed101 in `pagable 0.4.1`,
`src/pagable_arc.rs:740`. The compiler measures
`PagableArcInner<[usize; 4]>` as40 bytes, while the unconditional32-bit budget
asserts48 bytes (`[usize; 12]`). Original log/receipt:
`.cache/android-codex-20261212/armv7-rustix-kind-candidate.{log,json}`.
The receipt explicitly records the one dirty candidate file and its SHA;
it is not represented as a clean ef8 build or successful complete SDK.

The existing source explicitly handles64/32-bit targets, with its32-bit
comment referring to wasm32. The private inner type has Rust layout and is
accessed through typed fields/Arc; this assertion is a footprint budget, not a
serialized record size or a pointer-offset cast. No code in this file uses a
fixed48-byte offset/size to access the object. The attached device advertises
both arm64-v8a and armeabi-v7a, so actual32-bit controls are possible after
compilation; the ABI is not removed.

The narrow candidate keeps an exact equality assertion for Android ARM32's
measured10-word layout and leaves the existing64-bit and other32-bit budgets
unchanged. It does not delete the check, replace it with a loose upper bound,
alter the structure or change paging/refcount behavior. Existing upstream
package/version/registry identity remains fixed; this local source patch and
the corresponding directory-source file checksum must be recorded explicitly.
No new library or compatibility execution core is introduced.

This is additional Android-only SDK patch scope outside the common mobile
host, Native ABI and iOS adapter. Whole-target compilation and existing paging
behavior still need verification. A passing layout assertion alone is not
Android product integration or runtime acceptance.
