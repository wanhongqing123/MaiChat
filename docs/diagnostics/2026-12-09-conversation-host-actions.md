# Source-scoped conversation host actions

2026-12-09, Windows11 / Qt6.12 / normal Release OFF/OFF build. Shared rows own
presentation; MainWindow owns the existing preview/save/contact-picker services.
Source panels retain reply, permission and bounded tool-field authority. The
ordinary HostBinder injects only forward/image/video/file/save actions and never
constructs content widgets or exposes SDK/controller pointers to the row.

Forward captures the row's actionLease at invocation, carries it through source
preparation and the real accepted-contact picker, and rechecks after selection.
The existing ordinary sender creates a new outgoing message from content rather
than treating a Core ID as a source SDK message ID. Preparation errors/empty or
pathless attachments are reported, not silently accepted. A once gate suppresses
duplicate preparation completion and repeated clicks while preparation is pending.
Ordinary IM preparation reads the latest matching in-memory source message by
its real peer/ID. Source reply/permission/tool-field callbacks are not replaced.

Both source panels receive a plain HostBinder setter; this checkpoint adds that
injection point only. The old media callback stays until its not-yet-complete
consumer migration removes it. This is not the full Creator renderer migration.
Only the explicitly coordinated MainWindow binding/forward/creation hunks changed;
group/history/width/App/DB ownership remains with the ordinary IM host work.

Root built the frozen Host source snapshot in the independent consumer: normal
maichat, MainWindow, row and source test targets linked0; runtime deployment gate
passed. Source values/hashes are in `host-checkpoint-build.json` under
`.cache/windows-post506-20261208/`; later Root Panel work was allowed to advance
after that copy and is not misrepresented as the same tested snapshot.

Actual source-level/real-widget checks through the public binder, common menu,
BroadcastDialog and ordinary Fake client sender:

- stale preparation across two same-row rebindings + normal exactly-once literal
  forward:4/0 including Qt lifecycle entries;
- binding invalidated or accepted contact removed while the real picker is open:
  4/0 including lifecycle entries, zero sends;
- selected MainWindow history/peer-switch native paths:6/0;
- shared row contract group at this source checkpoint:32/0.

First Host run had the stale case pass but the positive case timed out at300 s.
The test helper used QWidget::isAncestorOf for a separate dialog: Qt's visual
walk intentionally stops at child windows, so both driver and watchdog rejected
their own dialog. Only that test ownership check changed to QObject::parent;
no Host product behavior or assertion was weakened. The original fatal/timeout
receipt remains. The corrected test executable SHA-256 is
`067939071b63a19f5ac927e387023955ff40054241734cb3f921ad6e61253acb`.
Receipts: `host-binding-owner-fixed`, `host-picker-fences`, `host-mainwindow-history`
and `host-row-controls` under `.cache/core-stream-failure-20261208/`.

Fixtures use only temporary settings/memory state and owned contacts/content;
no live account, model request, system clipboard or OS share chooser is involved.
These tests do not establish Mac native GUI/customer-process acceptance, the
full source-media/tool migration or an installed Windows private package. The
frozen a985 Mac hotfix/user App and public5.0.6 assets remain unchanged.
