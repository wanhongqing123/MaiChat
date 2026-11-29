# Tool description refinement implementation plan

> **For agentic workers:** Use superpowers:executing-plans inline. Root is the sole production writer; independent audits/reviews are read-only and use separate owned outputs.

**Goal:** Reduce the descriptions actually supplied in fresh model declarations,
while keeping execution, permission, parameter and necessary usage contracts.

**Architecture:** Existing MaiTool/spec/registry/catalog/Responses paths remain.
Only description bodies, their comments and existing bundled reference guides
change. No new executor, CLI help parser, metadata cache or catalog migration.

**Tech stack:** C++17, current CMake normal-App consumer, ordinary Skill manager,
existing Core/Qt contract tests, local captured/default registry metadata.

## 1. Baseline and contracts

- [x] Trace MaiTool.cpp specForModel/metadata and ResponsesClient tools description.
- [x] Inspect actual Codex shell/view-image/patch specs with distinct local HEADs.
- [x] Capture actual default registry/spec/schema/grammar bytes from the existing
  normal Core archive without tools, credentials or network execution. Evidence:
  .cache/tool-description-refine-20261129/runtime-audit.
- [x] Extend MaiSkillTests::testBundledSkills to call actual skill_read for each
  guide and require the moved contract selectors listed below, plus the source
 16KiB bound. Build/run the unchanged-Core consumer first and preserve its RED.

The exact guide-read assertions are:

| Skill | Required reference material |
| --- | --- |
| builtin-agent | session_history, checkpoint_revision, next_offset_bytes, write_stdin, background_running, capture_complete |
| builtin-files | read-text, grep, next_cursor, *** Begin Patch, preview_id, cleanup_candidates_complete |
| builtin-media | ark_assets, LivenessFace, seedance_video, prepared_arguments, --unload |
| builtin-network-security | --cookie-jar, --max-redirs, mobile_browser, file_selection_required |
| builtin-vision | native_input_binding, image_pixel_width, screenshotId, image_coordinates_usable_for_input |

## 2. Land reachable references first

- [x] Add source-accurate sections to the existing five files under
  MaiAgent/resources/skills. Do not change their frontmatter or install them into
  user directories. No generic -h is promised for tools lacking that API.
- [x] builtin-agent covers original-history versus stored-checkpoint selectors,
  revision/original-byte paging, terminal wait/input/interrupt and owned services.
- [x] builtin-files carries the exact mobile command/flag subset, quoting/paging,
  a complete Codex patch example and bounded storage preview/confirmation semantics.
- [x] builtin-media carries Ark group/H5/Active asset preparation, paid Seedance
  identity/mode rules and the actual local llama library subset.
- [x] builtin-network-security carries the existing curl argument allowlist,
  redirect/header protection and session-owned browser/IOS manual file selection.
- [x] builtin-vision carries computer window-logical coordinates, pixel conversion,
  native-input ownership/ratios/cleanup and standalone screenshot boundaries.

## 3. Rewrite only description bodies

Edit the named class methods in these exact files; preserve the existing input
Schema and every execution/approval method:

- MaiAgent/AgentTools/MaiExecCommandTool.cpp: ExecCommandTool and WriteStdinTool.
- MaiAgent/AgentTools/MaiInProcessShellTool.cpp: MaiInProcessShellTool.
- MaiAgent/AgentTools/MaiSessionTools.cpp: ConversationHistoryTool.
- MaiAgent/AgentTools/MaiApplyPatchTool.cpp: MaiApplyPatchTool ordinary getter;
  preserve its model override and578-byte grammar exactly.
- MaiAgent/AgentTools/MaiToolOutputTool.cpp: ToolOutputReadTool.
- MaiAgent/AgentTools/MaiToolSearchTool.cpp: MaiToolSearchTool.
- MaiAgent/AgentTools/MaiSkillTool.cpp: MaiSkillTool.
- MaiAgent/AgentTools/MaiAppStorageTool.cpp: AppStorageTool.
- MaiAgent/AgentTools/MaiArkAssetTools.cpp: MaiArkAssetTool.
- MaiAgent/AgentTools/MaiArkMediaTools.cpp: MaiSeedanceVideoTool.
- MaiAgent/AgentTools/MaiScreenshotTool.cpp: MaiScreenshotTool.
- MaiAgent/AgentTools/MaiCurlCliTool.cpp: CurlCliTool; retain kSupportedArguments
  for validation/error reporting, removing only its redundant heading expansion.
- MaiAgent/AgentTools/MaiLlamaTools.cpp: MaiLlamaTool.
- MaiAgent/AgentTools/MaiFileTools.cpp: GlobTool and GrepTool.
- MaiChat/desktop/src/MaiChatTools/DesktopComputerSkyTool.cpp: DesktopComputerSkyTool.
- MaiChat/desktop/src/MaiChatTools/DesktopComputerInputTool.cpp: DesktopComputerInputTool.
- MaiChat/MaiChatTools/MaiMobileHostTools.cpp: MaiMobileBrowserTool.
- MaiAgent/include/MaiTool.h: correct description/snapshot/send comments only.

Use the reviewed short-purpose drafts as a starting point, retaining these
specific short-contract facts before shortening further:

| Heading | Contract that remains in its text |
| --- | --- |
| native exec | shell/cwd/approval, owned session, tty stdin, wait not lifetime, output_id reread, pipeline exit caveat, conditional Windows syntax/service lifetime |
| mobile exec | bounded file interpreter in App container, no OS process/PTY/session, no-overwrite copy/move, actual supported command subset |
| write_stdin | owned session, empty poll versus input approval/TTY, interrupt, new-only output/readback |
| history/output | current conversation, untrusted original data, byte/revision continuation, capture/page completeness, checkpoint is not last request |
| patch | Codex markers, Add overwrite, ordered partial failure and inspect-before-retry; freeform override unchanged |
| search/Skill | compatible/public metadata, select names for next request, exact Skill identity and explicit-only rule, no permission/script execution grant |
| computer/input | current observed identities, verified coordinate mapping/units, secure manual input, one-owner cleanup and no basic-action aliases |
| Ark/Seedance | real-person H5/LivenessFace versus fictional AIGC, Active typed assets/project identity, prepare before explicit paid submission, actual disabled2.5 and cancel/delete limits |
| storage | preview-first, bounded regenerable scope, delivered/model protection, confirmed single-use unchanged-file execution and exactness/coverage flags |
| screenshot/browser | actual capture/page scope, ownership/approval, image is not an input binding, verify action results, manual secure/IOS picker flow |
| curl/llama/search | actual bounded library subset, redirect/TLS/data scope, CPU-only local files/no-download/preemption, cursor/coverage truth |

- [x] Format only the changed C++ ranges with the repository clang-format style.
- [x] Compare production tokens outside description bodies/comments to baseline;
  parametersSchema, spec overrides/grammars, requires* and execute must remain.

## 4. Verify real consumers and budget boundaries

- [x] Build normal App/Core and reuse the same owned metadata consumer against
  the new actual archive, with separate post outputs. Compare all schema/grammar
  bytes and names to baseline; report description and canonical-definition bytes
  separately from provider wire JSON and estimated tokens.
- [x] Run official run-tests-windows.ps1 for the existing catalog, discovery,
  help, Skill/runtime, shell/unified-exec/mobile-script, patch/history/storage,
  provider-media, computer contracts and mobile host mocks affected by this text.
  At least the required eight Core suites must pass; no real provider/hardware
  tool is executed just to test its description.
- [x] Keep every actual request under its existing4k/8k reserve guard. If the
  small fixture progresses further because headings are cheaper, report that
  observed boundary without forcing an old failure step or claiming all fit.
- [x] Review final text/contract diff, then commit/push a single coherent source
  change. Give Mac that exact source for normal consumer and guide-byte checks;
  no new install, public package or provider request follows automatically.

## 5. Delivery evidence

- [x] Record before/after consumer identity, bytes, unchanged schema/grammar,
  source/payload chain, guides reached via actual API, tests and platform limits
  in docs/diagnostics/2026-11-29-tool-description-refinement.md.
- [x] State that frozen v5/summary-v1 descriptors are preserved and no already
  installed build was replaced by this source-only change.

## Current checkpoint

Windows normal App/build,14 registered Core/host suites and private-profile smoke
passed. Before/post actual default44 consumers and four localhost POSTs show
unchanged schema/grammar/name/order and only description wire changes. Guide
reachability is RED25 missing references to GREEN. Exact4k/8k owned loops
completed within guards. Standalone-only source suites not present in this
normal desktop catalog were not run; their execution/schema code is unchanged.
Source change b97af047 was committed/pushed and consumed by Mac. Normal Mac App,
iOS Simulator compile and five-guide resource/skill_read checks passed. Initial
Mac suites were13/14, exposing a pre-existing Windows-only screenshot-coordinate
assumption in desktop_computer_sky. The test-only platform correction preserves
product guards; its targeted Windows and Mac reruns both passed.
The original failure evidence is retained. No install or public package is
triggered by this source-only work.
