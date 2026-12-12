> Layout update (2026-12-12): the independent Agent now lives at repository-root
> `CodexAgent/`, beside `MaiAgent/` and `MaiChat/`, and is pinned as a Git submodule.
> The original flat-import evidence below is historical; current build input is
> the exact CodexAgent gitlink. See the module-migration diagnostic.

# Pinned embedded Codex source input

2026-12-11, macOS arm64. Requested fork/branch: wanhongqing123/codex,
maichat/agent. Base source is fixedb2c2e86ea0fd25ca0a7734ae15b4f8b63d8fc20a;
runtime/host-only auth implementation is6675191383. Exporter2179b3e20d plus
0f1c89465c provides committed-ref export; working files and Git/target directories
are not copied. No package version/source/checksum was upgraded.

Export removes49 unused Rust workspace members and the standalone TypeScript
app-server SDK, prunes309 unused lock packages and two Cargo-classified unused
Git patches (crossterm/V8). Generic MCP and supplier HTTP clients remain. The
normal runtime graph is identical to the original entry (826 package names;
TUI/CLI/app-server runtime/daemon/host clients absent). Protocol types and required
nested test-support crates remain and are not server runtime entry points.

Sources are flat tracked files under MaiAgent/third_party/codex. MAI_UPSTREAM.json
records6363 base file SHA256 values; MAI_CRATES.json records1084 pinned
registry/Git directory-source packages, actual source-tree SHA256, declared
licenses and provided notices. All55940 Cargo-vendored files were inventoried; every file declared in the
Cargo checksum manifests was verified. Source bytes total approximately1.39GB including the locked crates;
this is reproducible build input, not installed application size. No nested Git
repository or secondary checkout is required by the consumer build.

Actual checks: initially empty owned Cargo home + directory-source replacement,
--offline/--locked normal graph resolution passed. Staging compile passed0 in
3m19s. Actual final third_party product-directory compile then passed0 in3m01s
using Rust1.99.1, dev-small and3 build jobs, reusing the existing Rust target
directory. Incremental snapshots stayed0 bytes. Compiler's existing unused
include_internal warning remains; no target-device/runtime or release-size claim.
Windows core.autocrlf=true representative source/checksum Git blob identities
were checked. Root .gitattributes disables automatic text conversion for this
source tree, retaining upstream explicit LF/CRLF fixture rules.

Original failures retained under .cache/codex-embedding-20261211: first export
omitted nested app-server test support; corrected filtering retains only that
selected support subtree. --locked correctly rejected an unpruned workspace
lock; offline normalization only removed unused entries. Offline Cargo vendor
first lacked a pinned Windows crate, so locked source download populated it.
The preliminary vendor directory collided with upstream vendor/bubblewrap in an
owned staging copy; final locked crates use the separate rust-vendor directory
and original bubblewrap bytes remain. An outside-working-directory --manifest-path
invocation did not discover Cargo source replacements and failed; the passing
invocation runs from the actual codex-rs directory. These are build/export controls,
not product failures or target acceptance.

After final source validation, removed only four owned staging source copies
(286310249 logical bytes), retaining their per-file manifests, export command
failures and all final source/compiled evidence. Original release packages, other
platform caches, user work and running applications were untouched.

Native approval/question/history/tool-detail bindings, UI backend selection and
full target-platform acceptance remain separate ongoing work. No version line,
tag, release asset, installation, foregrounding or restart is part of this input.
