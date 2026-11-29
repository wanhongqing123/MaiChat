# Bundled Skill creator implementation plan

> Execute the authorized scope inline, with the named Mac resource/test writer
> and Root as the only integrator. Preserve unrelated main work and private lanes.

**Goal:** Supply a default discoverable, on-demand Skill creation/update guide.

**Architecture:** Add one exact-byte embedded SKILL.md through the existing
MaiBuiltinSkills.cmake glob. Reuse MaiSkillManager, skill_read and ordinary file
tools; leave schemas, permissions and executors unchanged.

**Tech Stack:** Shared C++ Core, CMake resources, existing Skill tests and fake model.

## 1. Contracts and failing acceptance

- [x] Read resource generation, host enable flags, metadata/read and installer contracts.
- [x] Allocate only the new resource and MaiSkillTests/MaiSkillRuntimeTests to Mac.
- [ ] Review the incoming test-only delta against baseline67095b41.
- [ ] In the normal Windows private lane, apply only the tests, build relevant
  targets and run `^(MaiSkillTests|MaiSkillRuntimeTests)$` through the official
  wrapper. Preserve missing-creator failures and exact source/binary identities.

Tests must request `builtin:builtin-skill-creator` through the actual manager and
makeMaiSkillTool, exercise metadata discoverability and ensure its body is absent
until requested. Update old exact resource counts from5 to6 and collision totals
from6 to7 while preserving the distinct original user resource and ambiguous-name
rejection. Check meaningful authoring contracts rather than exact prose layout.

## 2. Resource integration

- [ ] Review the complete guide against the design and actual registered file APIs.
- [ ] Apply `MaiAgent/resources/skills/builtin-skill-creator/SKILL.md` from the
  frozen source delta. Preserve the other five resource bodies byte-for-byte.
- [ ] Build normal Core/Skill targets so the existing glob regenerates the resource;
  rerun the same acceptance tests and retain separate GREEN evidence.
- [ ] Verify catalog metadata, exact read output, supported frontmatter and the
  existing16KiB bound. No new CMake platform copy or native tool is planned.

## 3. Normal consumers

- [ ] Build normal App and these registered targets in the private Windows lane:
  MaiSkillTests, MaiSkillRuntimeTests, MaiModelToolCatalogTests,
  MaiToolDiscoveryRuntimeTests, MaiToolHelpTests, MaiResponsesProtocolTests,
  MaiRuntimeTests and MaiUnifiedExecToolTests.
- [ ] Run those exact eight suites through run-tests-windows.ps1 with an anchored
  name regex, fresh profile and no live provider arguments.
- [ ] Verify all six original resource byte strings in actual normal Core/App;
  stage the normal App privately and run smoke with a clean runtime PATH/profile.
- [ ] Give Mac the exact integrated source or frozen overlays for normal Mac and
  existing iOS Simulator compile-only consumers. Do not install or publish.

## 4. Delivery

- [ ] Record RED/GREEN, normal consumers, exact source/byte bindings and platform
  boundaries in docs/diagnostics/2026-11-30-builtin-skill-creator.md.
- [ ] Update only Unreleased changelog entries; inspect final diff and preserved WIP.
- [ ] Commit/push on main, send the exact final SHA for Mac binding and report
  source completion separately from installed or released builds.
