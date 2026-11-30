# Compact desktop task panel

## Requested operation

After reviewing the existing Task dialog, the user requested less text and
provided a compact white rounded panel/list-icon reference. Click the top-right
list entry to open the task list directly, inspect name/state/next execution,
click a task for its full content and schedule, then edit or confirm cancellation.
List outside presses dismiss it. Editing and a date-picker popup keep the draft;
owner/session/account invalidation still closes the view through the original
caller's lifetime guards. No unrelated reference-screen data is fabricated.

The earlier clock-only entry is an intermediate iteration. Baseline for this
panel change is11d35a91. The panel is the same AgentSessionTaskDialog/QStackedWidget,
now a framed, nonmodal Qt::Tool window with custom rounded painting, anchored to
the existing toolbar button. It does not use QMenu or Qt::Popup for the editor.
The list delegate paints two metadata lines, with bounded visible row height and
scrolling for more. Header has New, Refresh and Close. Longer execution/permission/
timezone conditions are in a tooltip, with one concise necessary runtime line.
Existing-task actions live in details; cancellation captures the task and waits
for an explicit inline confirmation. Row mouse/keyboard activation opens details.
The existing Qt date/combo/spin controls retain their behavior with custom paint
cues, avoiding native boxed corners and missing dropdown affordances.

## Business boundary and verification

Normal Request, complete16KiB UTF-8 paging, revision checks, partial patches,
unchanged CRLF preservation, save retry identity and generation/owner guards stay
in the original implementation. No Core, schema, model path, dependency, version
or installed-user-App change is included. The old list-footer edit driver in
tests was changed to an actual row click; its business assertions remain.

Windows normal App and relevant targets compiled/deployed successfully. Original
seven Task contracts passed before changing the UI. The new row-activation test
first failed with the detail field still hidden, then passed through complete
read, zero cancellation before confirmation and exactly one bound cancellation
after confirmation. Outside/calendar draft retention also passed. The final
Task suite passed12/0 through the official Windows wrapper, including all seven
original cases and the three added interaction cases. Original local task-entry/
session-change and remote full-owner-instruction/lifetime cases also passed.

A final keyboard check found a real platform-dependent defect. Qt's list Return
can propagate to the dialog default button: Windows opened details then returned
to the list, while Mac opened the empty New form. New test+old product really
failed on Windows (hidden title, exit1/20.190s) and Mac (empty title versus owned
task title, exit1/0.938s). The TaskList subclass now accepts Enter/Return for a
selected index and emits standard activation once; other keys retain QListWidget
behavior. No Qt fork changes were made. The same full Task suite then passed12/0
on both platforms; mutations remain0 for keyboard detail activation.

Root inspected actual Windows list/details, disabled/canceled state, editor
inputs and draft-retention captures. Mac actual Cocoa fixtures used owned stored
messages and mock task reads. Real Reply menus set local/remote quote strips and
kept text drafts without Send. The actual task frame(714,184,440,218) aligned to
anchor(1120,143,34,34) using Qt's inclusive bottom+8px rule. List/details/calendar
and outside-edit draft retention were inspected. Task writes, real model streams
and clipboard actions were0 in that fixture. These visual images were taken
before the final keyboard-only two-file delta; they are not relabeled retakes.
Root viewed received Mac previews without assuming image-channel byte equality.

## Source and actual-build binding

The combined14-input source ZIP was395883B, SHA256
`048c750ed03a76a995610490b0a82de6c4a0b38d2fe42317342b99411f221593`.
The subsequent two-file keyboard delta was14645B, SHA256
`fa3235f87cf88cbeee927f0aa98eeef9aa91b627220b00bce9619083136ab635`.
Raw, canonical-LF and prior-input hashes were recorded separately. Including
unchanged verified popup inputs, Root checked17 final consumed source
fingerprints against current source.

Mac normal eight-target build passed0/29.747s, with Markdown34/0, Remote39/0,
Task11/0, six selected local cases8/0, two Host cases4/0 and IM raw-copy3/0.
After preserving those results/artifacts, the keyboard delta required only the
affected normal incremental build0/4.554s and Task12/0/0.769s. Previously passed
suites and visual segments were not rerun merely to relabel final artifacts.

Root rehashed the33174B final Mac safe ZIP, SHA256
`2fc25d92f15356ef14a5990edaee93c19265be1a7dca024d244f29f8e21cb864`,
all36 manifest members and the17 effective source fingerprints. Final Mac App
SHA`c40942ad46d9240a9e7d3389613007f6d0fc66cccafe6de7a1a7d58d783e6ed1`
passed its sole final sandboxed startup smoke0/3.421s, PID5203, minimum macOS14.4,
with six raw Skill bodies recorded in the actual binary. Large binaries remain
private on Mac and were not independently rehashed by Root.

Final Windows normal App SHA is
`df8f8ab2b4328740999efaf86e083a564e9803183658e8de3a525f52c25ccd1a`.
Root checked its six raw Skill bodies and full staging runtime, then ran an owned
System32-only-PATH smoke with exit0, PID15500, matching executable, AppLog and
loaded package Qt paths. Both consumers use existing normal build caches with
documented source overlays; these are not clean-checkout or live user-install
claims. All intermediate failed driver/preparation records and genuine REDs are
retained. Core tree remains b3163b38d28a8b8f9780135644cee959a41b839c.
