---
name: builtin-skill-creator
description: Create or update a reusable Skill with concise instructions and useful supporting resources.
---

# Create and update skills

Turn the user's repeatable workflow into a discoverable Skill, or improve an
existing Skill. Keep the requested outcome and scope; ask only for information
that changes what you need to create. Do not turn an example or past failure
into a rule for unrelated tasks.

This guide is bundled, read-only and self-contained. Read it with
`skill_read({"skill":"builtin:builtin-skill-creator"})` when needed. It is not a
native skill_create tool, an installer or an execution permission. A request to
create a Skill authorizes its relevant output files within the user's scope;
existing file-access and approval rules still apply to each actual operation.

## Select an output location

Inspect the current workspace and available file tools first. Prefer
`.agents/skills/<skill-name>/SKILL.md` relative to the actual session workspace.
Use a personal skill directory only when its actual host-provided location is
known, reachable and authorized; do not guess an OS home path. On mobile, stay
inside the App's allowed workspace/container. Do not use Codex-specific paths.

The bundled `builtin:` identity is a catalog identifier, not a writable path.
Do not replace bundled resources, create a shadow copy with a builtin name, or
modify application binaries to create a personal Skill. If the requested target
is inaccessible, explain the boundary and provide the proposed files through an
available artifact tool instead of claiming they were installed.

For an update, locate and read the exact existing Skill and relevant resources.
Resolve duplicate names by exact id/path, preserve unrelated files and optional
metadata, and apply the smallest useful change. For a new Skill, choose a short
lowercase name using letters, digits and hyphens (under 64 characters), match the
folder name and check that the destination is absent before writing.

## Write a small entrypoint

Use UTF-8 text with YAML frontmatter delimited by `---` on its own lines. Put
`name` and `description` in the frontmatter, then the Markdown instructions:

```markdown
---
name: project-log-review
description: Review project playback logs when investigating timing gaps.
---

# Playback log review

Locate the supplied logs and align their timestamps with the reported symptom.
Read the relevant bounded records before drawing a conclusion. Preserve original
files and separate observed facts from hypotheses and missing evidence.
```

Make the description a short action and trigger, not a full tutorial. The body
should contain the workflow's non-obvious steps, decision criteria and essential
constraints. Avoid repeating generic model capabilities, tool schemas or the
same instructions in multiple places. Remove unfinished template placeholders.
Keep facts about tools, paths and supported options specific to this host.

For compatible frontmatter, use plain single-line scalars or correctly quoted
scalars for values containing YAML punctuation. The manager supports a bounded
YAML subset, not arbitrary YAML tags, anchors or executable configuration.
Additional metadata never grants tool access, dependencies or permissions.
An agents/openai.yaml file is not required to create a MaiChat Skill.

## Add resources only when useful

A simple Skill needs only SKILL.md. Add references/ for substantial conditional
instructions, scripts/ for concrete repeatable automation, or assets/ for files
used in the output only when the task benefits from them. Do not add empty
folders or copy a whole manual. Link each reference from the entrypoint and say
when to read it; resolve paths relative to that Skill's SKILL.md directory.
Read only the relevant resource through the available file tools.

Do not assume Python, an OS shell, here-documents, Codex helper scripts or a
package manager exists. Use the actual registered tools; discover file help with
`tool_help({"arguments":["files","-h"]})` and load schemas through tool_search.
The mobile exec_command is an in-process file interpreter, not an external
process launcher. Existing apply_patch supports text files across platforms;
follow its current FREEFORM or JSON schema. Add File can replace an existing
file, so inspect destination existence first. Patch operations are not a
multi-file transaction: after a partial failure, inspect the reported paths and
actual bytes before retrying rather than replaying the whole operation.

Creating a script does not authorize running it or installing its dependencies.
Only test scripts with available runtimes and permitted owned fixtures. Report
missing dependencies rather than downloading or executing them implicitly.
skill_install discovers and installs public GitHub skills on request; it is not
an API to register a local draft or overwrite an existing Skill.

## Verify and make available

Read back the complete files. Check frontmatter, name/folder agreement, concise
trigger, valid relative links and relevant behavior. There is no bundled Python
validator or skill_create command to invoke. If a runtime/helper is absent, do
not invent a passing validation result.

MaiChat refreshes disk Skill discovery on the next user input. A new or changed
file is not guaranteed to appear during the current turn, and an existing
session's frozen catalog header is not rewritten. After that refresh, use
`skill_read({"mode":"discover","query":"project-log-review"})` to find the
actual id, then `skill_read({"skill":"<returned-id>"})` to check the complete
instructions. A unique `$project-log-review` explicitly selects the Skill;
use an exact discovered id/path when names are ambiguous. Reading does not run
scripts. Format/discovery success alone does not prove the workflow is correct.

When warranted, try a representative owned task and inspect its outputs. Keep
trials within the authorized user scope; do not start paid API calls or unrelated
external actions merely because the Skill suggests a test. Report the output location, what
was checked, how to select the Skill, and any untested runtime or platform
boundary. Do not claim an App update, installation on another device or a
publication merely because a local Skill file was created.
