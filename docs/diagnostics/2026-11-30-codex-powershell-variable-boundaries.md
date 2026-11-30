# Codex PowerShell variable boundaries

The user asked whether executing shell commands in Codex can make cmd consume
PowerShell variables. Investigation on Windows, 2026-11-30 Asia/Shanghai used
only owned synthetic variables/scripts and process name/PID/image metadata.
No user command lines, credentials, model calls or product code were inspected
or modified for this probe.

## Actual executable and source boundary

The current tool parent executable reports
codex-cli0.167.1+multi-ai.e58bf8f523 and SHA256
01f2a9522243624dab7cf9d05f41920c5b149bd1aa0f045641b616bea139c971.
The independently inspected local Codex checkout is
8b2c84ddccafe40dc0dc09f9f52bcbdc9dc45d66. That checkout was not rebuilt and
is not claimed to be the exact installed fork's source.

Actual exec_command calls in both pipe and TTY modes, with login=false, printed
the assigned owned variable intact. Pipe child PID25064 and TTY child PID32436
were powershell.exe, each with immediate parent codex.exe PID19464. No cmd.exe
was the intermediate parent of either observed PowerShell child.

The local source independently explains the normal selected-PowerShell route:

- core/src/tools/handlers/unified_exec.rs121 passes the command to
  Shell.derive_exec_args.
- core/src/shell.rs32 creates executable/-NoProfile(optional)/-Command/script
  arguments directly. Cmd is a separate shell-type branch.
- utils/pty/src/pipe.rs128 creates Command::new(program) and adds each argument.
- utils/pty/src/win/psuedocon.rs265 uses the explicit program; ComSpec/cmd.exe
  is only the default-program fallback, not a wrapper around every shell.
- shell-command/src/powershell.rs15 prefixes output encoding without replacing
  script variables. The same file100 has a cmd/C/pwsh/$PSHOME discovery probe;
  that is executable discovery, not the submitted-script execution route.

## Controlled reproduction

Private inputs, outputs and hashes are under
.cache/codex-powershell-boundary-20261130. The Python harness uses direct Windows
process creation, with no implicit Python shell=True wrapper.

| Case | Actual observation |
| --- | --- |
| PowerShell receives owned assignment/script directly | inner, exit0 |
| Explicit correctly quoted cmd then PowerShell | inner, exit0; dollar variable preserved |
| Outer PowerShell uses a double-quoted child script | empty stdout and440B stderr; outer interpolation removed the variable before child parsing |
| Outer PowerShell uses a literal single-quoted child script | inner, exit0 |
| UTF-16LE encoded PowerShell child script | inner, exit0 |
| Assignment in one process, read in a new process | empty; ordinary local variables do not cross processes |

The failing nested double-quote case returned exit0 because a later successful
Console.WriteLine followed the command error. Exit status alone therefore would
have missed this loss; stderr and exact output were checked as well.

The first explicit-cmd preparation attempt used Python's generic argv quoting
around an already quoted command string. cmd rejected the escaped executable
quotes before PowerShell launched. Those original outputs remain separately
saved as preparation-cmd-argv; the corrected raw Windows cmd command line above
is the actual dollar-variable test. This quoting failure is not evidence that
cmd interpreted or removed a PowerShell dollar variable.

## Result and practical boundary

The normal Codex PowerShell execution observed here does not add cmd in between
and preserved variables in both tested terminal modes. Nested interpreters can
still lose content: an outer PowerShell double-quoted string expands dollar
variables before spawning a child, while cmd adds its own quoting, percent and
metacharacter rules when explicitly selected. Prefer direct PowerShell script
text; use a script file or the appropriate encoded-command boundary when a
nested process is required. These findings do not assert that every wrapper,
sandbox configuration, shell override or third-party launcher is equivalent.
