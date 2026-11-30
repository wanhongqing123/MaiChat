# Desktop message action popup

## Request, baseline and reproduction

From a local or remote creation-center conversation, select rendered text and
right-click a message. Copy, copy original data and select all should use the
same visual language as IM text messages. Without a selection, creation-center
Copy remains disabled; original-data copy still targets the clicked Markdown
item. Escape or an outside press should close the popup without a command.

The user subsequently required that this use a custom popup instead of QMenu.
The baseline is `09f5b1d1c5e74263f2ed959f97e73e41a7363cf0`. MarkdownView used
an unstyled QMenu while IM had separate rounded-card styling and line icons.
An initial QMenu-styling candidate was superseded before publication; its
consumer/capture records are intermediate evidence, not the delivered design.

## Implementation and boundaries

`widgets/ActionPopup.h` is a Qt-only QFrame/Qt::Popup containing action rows,
without QMenu or a native menu. IM text messages and MarkdownView use this same
component. The UI layer supplies shared icons, UiZoom metrics, rounded white
card, separators, disabled feedback and hover/keyboard focus presentation via
`ui/MessageContextMenu.h`. Both creation-center panels install the presentation
callback, as does the existing Markdown file preview. The standalone Markdown
library does not link back to UiZoom or the application UI library.

Existing actions, selection rules and copy/key handlers remain responsible for
their commands. A borrowed QAction is not reparented; its destruction disables
its row. QToolButton invokes that action once. Up/Down/Home/End skip disabled
rows, Enter executes the focused row, and Escape/outside press dismiss the
popup. The stack popup borrows its owner and uses a transient window relation;
owner hide/destruction dismisses it rather than deleting a stack widget during
the nested event loop. Callers check their own lifetime after exec. Markdown
original-data copy retains the clicked source before waiting, since streaming
or page replacement can remove its item while the popup is open.

The existing non-text IM menus remain outside this change; their former QMenu
presentation was moved into the helper without changing their handlers. The
new message-menu convention is recorded in both MaiChat/AGENTS.md and CLAUDE.md.
No Core, CMake, dependency, schema, version, model, permission or release change
is involved. This does not replace an installed desktop application.

## Windows verification

The normal MSVC/Qt6.12.0 Windows consumer is the existing private build with
canonical source overlays, not a clean final-commit checkout. The nine product/
test inputs are bound by the source-only v3 ZIP, 262996 bytes, SHA256
`73fcb428cce90d34b7c19327760d33b49c87393f355ad91ad71d748a3ce0dddd`.
Its manifest records original raw and normalized LF sizes/hashes separately.
All Windows tests entered through `run-tests-windows.ps1`.

- The new keyboard navigation case first failed with a null returned action;
  after implementing navigation it passed with one action invocation. Escape
  already dismissed without a command. The final full MarkdownViewTest run
  passed 34/0, including owner destruction and a window-system outside press.
- The original `copiesOriginalMarkdownFromMessageContextMenu` passed with its
  original source-syntax assertion. Its final normal run reported 3/0 including
  init/cleanup; it is not a complete MainWindow test-suite claim.
- The existing file-preview target built with exit0/8.349s. Its ordinary shared
  Markdown/table, long-Markdown scrolling and Escape-close cases each passed,
  covering the additional existing Markdown consumer without changing its tests.
- Normal App and relevant targets compiled successfully. Separate private
  capture-only copies of the two panel tests and MainWindow test exercised real
  contextMenuEvent paths using owned messages; no real provider or user App was
  used. Main test sources were never changed by these capture hooks. The three
  private copies were restored exactly and their normal targets rebuilt with
  exit0/17.321s before the final ordinary contract run.
- Root inspected actual local/remote selected/unselected and 150% zoom popup
  images, plus the actual IM text popup. An intermediate transparent-card image
  exposed missing top-level background painting; explicit PE_Widget drawing
  fixed it. Final images show the card, aligned action labels/icons, separators
  and gray disabled Copy. These are real component captures, not mockups.

The normal App completed windeployqt and PE/runtime verification. Its executable
is 190989824 bytes, SHA256
`676e7a8210b6e67d9632c03fdb08afac95fffb9582f60838f368e5e89559d6aa`.
All six built-in Skill source bodies were checked in the actual executable.
An owned full staging directory passed `--smoke`, exit0/1.530s, PID41412;
the executable path/hash, AppLog and loaded package Qt paths matched, with a
System32-only PATH and the established exact-Qt known-folder isolation proof.
This was a private validation directory, not a user installation or release ZIP.

## Cross-platform boundary

Mac normally built the same v3 App/Markdown/MainWindow/file-preview targets
with exit0/29.488s. Full offscreen Markdown passed34/0/1.350s, the original IM
raw-copy case3/0/2.368s and two original Markdown file-preview cases4/0. The
source ZIP and all nine raw/LF manifest entries were checked before canonical-LF
application. Actual Cocoa contextMenuEvent captures show QFrame/Qt::Popup for
local/remote selected/unselected cases and local150% zoom. Root viewed the three
received previews, without assuming image-channel bytes equal original PNGs.

Root verified the22926B safe ZIP, SHA256
`2927e35178d029daf954753c51e9dc9bb3b090733d4eb33022cba9b541a70586`,
all23 manifest members and all nine consumed LF fingerprints against b3bfdc2f
Git blobs. Mac normal sandboxed App smoke passed0/11.531s, PID91487, actual App
SHA`39ac542217fca3e1e789e1a0f45efb117fe39e17208d91ff557d115055249cc2`,
minimum macOS14.4 and all six raw Skill bodies recorded in the actual artifact.
Large binaries were not transferred for Root rehash. An initial exit12 was an
owned fixture's incorrect remote segment ID, fixed to the actual message ID;
it was retained as preparation evidence. Two pre-existing hidden local QMenu
objects are not evidence of a presented native menu: the observed popup object
and implemented path are QFrame. Probe modelStreams and copy invocations were0.

The user later requested creation-center Reply and lighter task presentation;
those are separate changes layered on this verified popup baseline.
No iOS/Android source or installed build is part of this desktop menu change.
