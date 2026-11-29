# Default bundled Skill creator

## Reproduction and expected behavior

The user requested that skill-creator ship with MaiChat by default. Baseline
67095b419ca479c4101ebc0e8aa4d0ac8b69d12d has five built-in guides and no
creator resource. With existing Desktop/mobile host flags enabled, metadata
discovery must find the new guide; skill_read must return its full body only
when selected. No native skill_create function or new execution permission is
needed. Creating a user Skill remains an ordinary authorized file operation.

## Implementation

Only one production resource was added:
MaiAgent/resources/skills/builtin-skill-creator/SKILL.md,6300 bytes, SHA256
2557d4c6b3da7d651f2ceb41b4c6abc51e6e93268c97301179fca58dfdc61faa.
The existing CONFIGURE_DEPENDS glob embeds it in the shared Core. No CMake,
manager, installer, tool Schema, permission or executor code changed. The
other five guides are unchanged. Its self-contained instructions cover scoped
output paths, a complete SKILL.md example, concise discovery text, relative
resources, available platform tools and next-user-input discovery. It does not
assume Python, Codex directories or a local-draft skill_install API. User-requested
tests retain the user's scope; the guide grants no implicit paid/external action.

Two existing test TUs gained real discovery/read/refresh checks. MaiSkillTests
also uses the ordinary maiApplyPatch core to create an owned workspace Skill
and relative reference, validates metadata and reads the files back. The fake
runtime reads the guide through skill_read, then discovers an authored Skill
on the next user input. This proves local contracts, not generative quality.

## Actual RED and GREEN

The final test sources have SHA256
25e311fab6e48c09c22fc8facaf5af3cdd5eae0a03664d7c22b8be622557179c
(MaiSkillTests) and
4b6b695471bd146aae7dc2ecb48ad859d078e1d7507973a91c1b5cf83f675566
(MaiSkillRuntimeTests). Without the resource, normal Windows build exited0 in
4.927s and the official wrapper failed both suites: four missing count/discovery/
read checks plus three missing runtime metadata/body checks. Logs and both actual
RED binaries are preserved privately.

With the final resource and unchanged tests, normal Core/Skill build exited0 in
65.917s, including56s normal configure; the same two suites passed. The eight
required relevant suites then passed in18.68s CTest (wrapper19.54s): Skill,
SkillRuntime, ModelToolCatalog, ToolDiscoveryRuntime, ToolHelp, ResponsesProtocol,
Runtime and UnifiedExec. No live arguments or provider requests were used.

Normal Windows App and UI consumers were built concurrently with the user's
separately requested header/arrow work. Their final App SHA256 is
49b042a990d9e0a477a4156e5e1ec99c320e4ffccb35d4c95b8f8875f1feebf3.
All six exact source byte strings were found in that actual App and normal Core
archive. A private runtime copy with System32-only PATH/fresh profile passed
smoke (PID61996). This App includes the separate UI delta; it is not described
as a creator-only binary or an installed/released build.

Mac supplied normal creator-only App/Skill/Runtime/Discovery build0 in11.087s,
three CTests0 in3.980s and private-profile smoke0 in3.375s. Actual local App SHA256
1b50662c56ab98b1fc235be3093f3438f6920a54aeeae757ea827bdbf27a8aaf.
The final same-TU missing-resource RED had the same four plus three failures.
Normal iOS Simulator shared Core/maichat_mobile compilation exited0 in4.556s;
there was no signing, installation or execution. Mac verified all six raw guide
bodies in actual App/Core/Skill binary and iOS Core; the adapter archive is not
claimed to contain its linked Core's bytes.

## Evidence and limits

Root verified Mac's61289-byte safe archive SHA256
eef4779f01bba582a7ec73d3473308cf6744f2092d027a5876914ed8c1565682,
all22 manifest members, exact original test inputs and three final posts. Large
Mac binaries were not transferred, so their hashes/byte observations remain
sender-side receipts. Private records live under
.cache/builtin-skill-creator-20261130; the UI build/smoke evidence is under
.cache/agent-header-disclosure-20261130. Preparation-only wrong-case Git object
lookup and an unsent PowerShell quotation error were corrected without product
changes or external effects; neither is a product RED.

Published4.0.4 and installed iOS238 are unchanged. No actual user Skill directory,
backend, model provider, signing, installation or release window was opened.
Android was not compiled in this task; common Core embedding is not represented
as Android runtime validation. Frozen existing catalog prompts remain unchanged;
newly discovered metadata and normal next-input refresh expose the new resource.
