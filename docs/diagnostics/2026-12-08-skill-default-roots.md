# Default compatible Skill directories

2026-12-08, Windows. Reproduction: put a valid `SKILL.md` under each
`.codex/skills/<name>`, `.claude/skills/<name>` and `.agent/skills/<name>`
in an owned workspace or user home, then request the ordinary Skill catalog.
Previously these directories were absent unless explicitly configured.

The shared `MaiSkillManager` now discovers these three defaults alongside the
existing `.agents/skills`. Workspace ancestor traversal still stops at the
nearest repository marker. Only the `skills` subdirectories are scanned;
neighboring account/configuration files are not new discovery roots. Canonical
path deduplication, lazy body reads, scope, budgets and explicit disambiguation
for duplicate names keep their existing behavior. The ordinary API and model
tool path use this same catalog implementation.

The owned eight-directory fixture first produced ten failed assertions with
the old implementation. Updated discovery passes with all eight entries,
separate workspace/home bodies and duplicate-name rejection; repeated explicit
roots remain deduplicated. The prior singular-root exclusion assertion was
updated to the user's newly requested inclusion; malformed metadata, hidden
directories and error-count assertions remain intact.

Root ran the registered Windows `MaiSkillTests` and `MaiSkillRuntimeTests`
through `run-tests-windows.ps1`: both exited 0. Retained receipts are
`.cache/core-stream-failure-20261208/final-skill-roots.json` and
`final-skill-runtime.json`; executable SHA-256 values are respectively
`002fab39e75621b910eb0f095873acc990209f91f9f588dbc4b222ea9635f9a4`
and `dfd6fa37479c63bee6899e63e4711a2c7526402f251035f570dd7d4864b86d0b`.
The existing consumer checkout was based on `b356f793` with recorded task
overlays; this is source/API validation, not an installed desktop package claim.
No user Skill or credential file was used. The pre-existing paused bundled
Skill draft was preserved byte-for-byte and is not part of this change.
