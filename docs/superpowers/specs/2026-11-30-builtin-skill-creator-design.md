# Bundled Skill creator

The user explicitly requested that MaiChat provide skill-creator by default.
Baseline is67095b419ca479c4101ebc0e8aa4d0ac8b69d12d. This authorizes the
bundled guide and normal owned validation, not installation of an App, publication
of a Release, model-provider requests or changes to real user Skill directories.

## Selected approach

Add one self-contained resource at
`MaiAgent/resources/skills/builtin-skill-creator/SKILL.md`, with
`name: builtin-skill-creator` and a short creation/update discovery description.
The existing CMake glob embeds exact bytes in the shared Core. Desktop and mobile
hosts already enable includeBuiltinSkills. Normal metadata discovery and skill_read
therefore expose the same guide on supported platforms, without another executor.

A new native skill_create function would duplicate ordinary file operations and
expand the tool protocol. Copying a template into each user's directory would add
writes and ownership conflicts. Neither is needed to satisfy the user's request.
The resource approach follows the already-authorized product direction.

## Instructions and contracts

Explain how to create or update a focused Skill using existing available file
tools. Prefer an authorized workspace `.agents/skills/<name>/SKILL.md`; a personal
destination is used only when actually available and authorized by the host.
Read existing files before editing and preserve unrelated content. The built-in
guide itself is read-only; do not promise to modify builtin resources at runtime.

Include one complete minimal UTF-8 SKILL.md example with YAML name/description,
purpose and useful workflow. Teach concise discovery text, supported frontmatter,
relative supporting resources and progressive disclosure. Use scripts only when
available and helpful; do not require Python, a shell, Codex paths or openai.yaml
for basic creation on iOS/Android. Instructions do not grant permissions or install
dependencies. Distinguish template/frontmatter checks from observed workflow tests.

skill_install is a public-repository discovery/install API with no overwrite; it
is not the local authoring API. New disk Skills become discoverable through the
existing next-input/catalog refresh behavior. Report the actual path and any
validation or platform limitation; never promise immediate replacement of a frozen
catalog. Use exact IDs when names are ambiguous. Keep the built-in body below the
existing16KiB source limit, without adding unreachable external references.

## Acceptance and ownership

Mac owns the new resource and narrow MaiSkillTests/MaiSkillRuntimeTests edits,
supplying before/post bytes and a source-only delta. Root owns integration,
independent Windows validation, documentation and the sole commit/push. No one
changes the existing discovery/execution/permission implementation to make tests pass.

Before adding the resource, verify a missing-resource failure through actual
manager/discovery/skill_read and a local fake-model runtime path. Then verify the
same tests against the embedded resource, collision handling and no user-directory
population. Existing capped discovery and exact-ID behavior remain valid with six
resources. Confirm new metadata is visible while full body remains on demand.

Build normal Windows App/Core and at least the required eight relevant registered
suites through run-tests-windows.ps1. Check actual generated/compiled bytes and a
private-profile App smoke. Mac performs normal consumers and on-demand checks;
iOS may compile the existing Simulator consumer and inspect the resource bytes,
without signing, booting a device or installing. Record exact commits, canonical
resources/TUs, binaries and verification limits in diagnostics. Published4.0.4
and the installed iOS238 App remain unchanged.
