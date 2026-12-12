# CodexAgent sibling submodule migration

User-directed change on2026-12-12: Codex is an independent Agent beside
MaiAgent, not a dependency located inside MaiAgent/third_party. The user also
explicitly requested Git submodule management. These requests override the
older generic dependency-placement/no-new-submodule rule only for this module.

Expected operations:

1. From a fresh parent checkout, run `git submodule update --init CodexAgent`.
2. The root contains `MaiChat/`, `MaiAgent/`, and `CodexAgent/` as siblings.
3. Build normal desktop from the same existing CMake cache. It consumes only
   the exact CodexAgent gitlink, using the existing pinned Rust toolchain/cache.
4. Model/credential/history behavior remains unchanged. No user App operation,
   release version/tag/asset action or extra dependency is part of this migration.

The module repository is `https://github.com/wanhongqing123/codex.git`, branch
`maichat/agent`. Gitlink commits are exact inputs; branch metadata does not make
a normal build update to a floating remote head. Existing Qt submodules remain
unchanged. The module uses standard absorbed `.git` metadata in the parent
`.git/modules/CodexAgent`, not an unregistered nested repository.

Unlike the previous export-only arrangement, this branch now contains the
actual reduced workspace/tree. CLI/TUI/app-server runtime sources and root
CLI/SDK trees are omitted; shared protocol/test-support types remain. Existing
locked dependency sources and notices are retained in the module, with no
crate submodules. Empty owned CARGO_HOME plus offline/locked resolution passes.
The module has its own byte-preserving .gitattributes; parent attributes cannot
ensure dependency checksum bytes inside a submodule on Windows.

Source was moved in place to avoid a second1.4GiB working copy. Initial move
checks find zero mismatches across the6376 original base-file hashes. The
preexisting source-base manifest remains an upstream/base identity; the actual
module identity is the Git commit in the parent index. Module README, aligned
AGENTS/CLAUDE, attributes and exporter manifest-self exclusion are local layout
maintenance. No Rust execution, model, permissions or SDK algorithm is changed.
The previously present own `host_routes.rs` fixture was missing from the parent
index; it is now tracked in the module with the exact recorded bytes, so another
checkout receives the full fixture set.

The old `MaiAgent/third_party/codex-shell` notices are a separate historical
shell-source extraction and remain in place. They are not another Agent module
or a fallback build input for CodexAgent.

Validation receipts are under `.cache/codex-agent-module-20261212/`. Platform
build/runtime results and final gitlink identity are appended after completion.
No current user desktop/window/installed App is used for this source-layout task.

## Completed verification

Module gitlink:3a27ba966f472304f2dce0c0e185901acc004a16, remotely read back on
maichat/agent. Reduced-tree source commitcc4de40c2 plus lockfile-whitespace-only
follow-up3a27ba966 are both on the requested branch. Parent index mode160000,
absorbed Git file and clean module working tree are verified. Standard targeted
submodule update exits0; existing Qt module paths/commits are unchanged.

The module tracks62322 files. All6378 base/local manifest entries are tracked
and have matching hashes. The previously untracked owned host_routes fixture
is included. Actual CLI/TUI/root SDK and app-server package manifests are absent
from this module, while needed nested test support is retained. No Git blob is
above50MiB. Byte-preserving attributes are active inside the module. Parent
AGENTS/CLAUDE and module AGENTS/CLAUDE each match exactly.

Empty owned CARGO_HOME with offline/locked cargo tree exits0. Runtime closure
audit exits0, excludes frontend runtimes/transports/host clients, and retains
generic MCP/model clients. No package version/source/checksum change or new
external dependency is introduced. Native CMake's only active source root is
the sibling module; a missing checkout now produces an explicit initialization
instruction. Historical source-import diagnostics remain marked historical.

Reused normal Release cache rebuilds from CodexAgent with optimized Rust release
and14.4 deployment target: build0, Cargo16m59s. Actual bundled library is
191660880B/SHAbe604d3c09bb159197649d680a40ece02119b3c2c33b83e64b8fd4c75de0a341;
helper21452528B/SHA88fd1b395c3c439ee465af2c6548bf9f01409459188a1c7d3ce28780ecfc689a.
Both child strict signatures and minOS14.4 pass. The exact new-path bundle
passes full native/host17/0/11646ms and generic source15/0/278ms.

No actual user GUI/App/installation, release version/tag/asset or other platform
acceptance is claimed. The module was moved in place; the original external fork
workspace and reusable build cache are preserved, not used as product source.
The first module push reached the remote but its local tracking-ref update raced
Git-directory absorption; that raw error is retained. The follow-up push and
independent remote-head readback both verify the final exact commit.
