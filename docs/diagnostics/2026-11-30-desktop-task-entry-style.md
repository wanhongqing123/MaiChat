# Desktop task entry presentation

The user identified the top-right Task button, rather than the task-management
dialog, as the requested visual change. Baseline is
`b3bfdc2ffcadb2a3a49248321fc0fe4a69702850`. The local panel used a blue text
button, while the remote panel used a separate text-button presentation.

The two constructors now use AgentTaskButton, a shared 34px neutral toolbar
button with a painted clock icon and hover/pressed/focus/disabled states. The
existing object names, accessible names, local dynamic tooltips, enable-state
and ordinary dialog callbacks stay with the panels. The icon-only remote entry
adds a descriptive tooltip. Local equal 76px wings remain unchanged; the remote
header retains its existing structure. No task dialog, CRUD, Core, schema,
version, dependency or user-installation change is included.

Windows normal App/local-panel/Host targets built with exit0/24.022s, including
windeployqt and runtime dependency checks. Through the official Windows test
wrapper, the original local task-entry/session-switch and model-provider-header
cases passed, as did remote ordinary-owner/full-instruction and owner/transport/
offline lifetime cases. The existing remote history/ordinary-text-routing case
also passed and produced the actual panel screenshot through its pre-existing
capture hook. No private test-source edits or CSS-mirror tests were used.

Root viewed the actual local enabled and remote disabled clock entries. The
local screenshot's separate default welcome-page scrollbar was then reported
by the user; that is a distinct follow-up, outside these three frozen inputs.

The private normal consumer uses canonical source overlays; its actual App SHA
is `e8c62db448f8ce0f511b4ee7232c5561c35b92cb476d51d761243748b3011c31`.
All six raw built-in Skill bodies were checked in that executable. An isolated
full staging directory passed --smoke with exit0, PID65392, matching actual
executable/AppLog/loaded package Qt paths and a System32-only PATH. This was not
an update to the installed desktop App. Source-only delivery to Mac contains
three inputs with raw and LF manifest fingerprints. Before Mac application, the
user supplied a new list-icon/compact-panel reference, superseding this clock
candidate. Its source package and Windows proof remain intermediate evidence;
the final presentation and combined Mac verification are recorded in
[the compact-panel record](2026-11-30-desktop-compact-task-panel.md).
