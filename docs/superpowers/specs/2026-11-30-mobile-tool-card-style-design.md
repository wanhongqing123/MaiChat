# Mobile tool card style alignment

The user explicitly requested iOS/Android tool cards match the desktop's lighter
presentation. Keep tool grouping, disclosure ownership, status wording, approvals,
detail pagination, task cancellation and execution unchanged.

iOS work is owned by the Mac collaborator in AIAssistantView.swift only: native
white/dynamic panel with a thin dynamic border and rounded corners, status badges,
soft blue detail panels, existing monospaced text and a larger tool-only chevron.
Any general expandable component keeps its original style by default.

Root owns Android AIAssistantPanel.java presentation. Wrap each existing tool's
summary/detail views in a rounded bordered panel. Style the existing status text
as a pill and enlarge the disclosure glyph while retaining underlying text and
content descriptions. Keep current view listeners and expanded IDs. Use native
theme-aware colors, existing typography roles and monospaced detail text; delivered
media/files, ordinary messages and reasoning views keep their current presentation.

Use existing normal builds and owned component tests. Exercise completed/error/
pending/running states, collapsed/expanded cards, long and multiline output,
same-owner streaming updates and detail loading. Capture owned native Android
View images where a normal cached renderer is available. No emulator/device is
created or installed to bypass missing runtime evidence. iOS normal Swift build
may run with signing disabled; no booted simulator means visual/runtime acceptance
must remain explicitly unverified. Preserve installed Apps and public Releases.

The desktop header/arrow and bundled creator changes remain separate commits.
The pre-existing first-chunk PID assumption in an owned desktop terminal test is
fixed only in that fixture, using bounded empty polls on the same capability.
It does not reopen production execution or affect this mobile styling scope.
