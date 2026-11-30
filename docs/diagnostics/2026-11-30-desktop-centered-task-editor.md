# Centered task editor

The user preferred the supplied centered wide task-edit reference and highlighted
its collapsed Advanced area. Baseline is d171bebc. The top-right task list remains
anchored and compact. New/edit use a centered680px card with name and content
above a grouped repeat/time area; Advanced defaults closed and shows actual
execution location, local timezone and runtime conditions. Editing Close returns
to the list when not busy; explicit owner/scope close retains its original full
dismissal behavior. Existing save and confirmed cancellation semantics remain.

The same AgentSessionTaskDialog/stack and Qt::Tool window stay alive across page
changes. No hide/reparent/modality remap is used to create the centered look.
QWidget documents visible modality changes as requiring hide/show, so an owner-
only child shade plus scoped input filtering protects the underlying window
without interrupting live callbacks or calendar popups. Unrelated application
windows are not captured or modified. Hide/list/destruction remove the shade;
every editor show restores its placement/shade without redoing the first-list
initialization. Public Request, byte paging, revisions, CRLF/no-op/partial patch,
retry identity, owner generation and model execution code are unchanged.

The three changed product/test inputs are TaskDialog.cpp/.h and its ordinary
test. The source ZIP is18745B, SHA256
`43dddccc3ff4dcbc64f6df4e861fd8299b413875b2ffada060263e4abca87e8e`,
with baseline, raw and canonical-LF fingerprints. Windows normal App/Task/Panel/
Host builds and deployment/runtime checks passed; final build exit0/17.685s.
All tests entered through the official Windows wrapper. Complete Task tests
passed13/0, including all twelve baseline checks, plus the new center/shade/
Advanced/draft/owner-release case. Original local task-entry and remote owner
full-instruction/lifetime cases also passed.

Three genuine failures were retained. First, the new case failed because the
old UI had no shade. Actual screenshot review then found that constructor
updateSelection re-enabled New before the queued initial list read, allowing
that read to replace a just-opened editor. A stronger processEvents/visible-title
assertion reproduced it before fixing the shown&&!busy gate. Independent review
also found hide→show retained the editor but failed to restore its shade; the
same-instance restore/blocked-owner assertion really failed before restoring the
editor presentation on every show. Final13/0 includes these strengthened checks.

Root viewed collapsed/expanded card captures and an owned combined-widget
preview. The combination draws only owned widget captures at real global
offsets; it does not capture the desktop or other applications. Save/operation
request counts remain unchanged by disclosure or backdrop interactions. Final
actual Windows App SHA is
`3ff0244ace820720f5b23dc70d332b51b38a3f68aee1ba50dfa53ec08debba05`.
Its six raw Skill bodies and deployed runtime were checked; private staged
--smoke passed0, PID33140, with matching executable/AppLog/package Qt paths and
System32-only PATH. This is an owned normal consumer with source overlays, not
an installation or clean-checkout claim.

Mac normally built App/Task/Panel/Host0/28.558s. Its initial offscreen result was
12pass/1fail at the new centering assertion: the fixed900px-wide owner at x80
extended outside offscreen's default800x800 screen, while the implementation
correctly clamps the card. The same unchanged test passed on actual Cocoa3/0;
the product was not modified to force a green virtual-screen result. A test-only
delta positions/sizes its owned window inside the queried available screen,
retaining the original center<60 and all interaction assertions and adding pure
geometry diagnostics. Delta ZIP4795B SHA256
`ce998b3d3aedb300f4fa4ef7e952f00e808b41738bbd0f9e674cdce25ae5fa3a`
is recorded separately. Windows Task13/0 passed with this final test. Mac
Task-only normal build0/3.019s and complete offscreen13/0/0.876s then passed.
The original Cocoa new case3/0 and two calendar/detail cases4/0 also passed,
including shade input block/release, Advanced field preservation, same-instance
hide/show and calendar/outside draft retention. Root viewed the received actual
Cocoa collapsed/composite and expanded previews; original image-channel byte
equality is not assumed. The owner composite uses owned captures, not a desktop
capture, and fixture mutation/model/send/clipboard counts were0.

Root rehashed the15028B final Mac safe ZIP, SHA256
`1db8ef9da04d759ee3b381d47b9a077eb917a0638243a8bede6f3e275ff13731`,
all23 manifest members and three final consumed canonical source fingerprints.
Final Mac App SHA is
`f5fe6312c81e0a11d536ad58890bef1ed54abcef32f81b21d2657c8711760809`;
its sole owned sandboxed startup smoke passed0/3.560s, PID29493, with AppLog in
the owned profile and network/real-user data/preferences/keychain access denied.
Minimum macOS14.4 and six raw Skill bodies were recorded in the actual artifact.
Large Mac binaries remain private and were not rehashed independently by Root.
No Core/mobile/service/dependency/version or installed-user-App change is part
of this task.
