# Local folder path cards

2026-12-08..09, Windows Qt. Reproduce by dragging a readable local folder into
the Creator composer with existing draft text. Previously `isFile()` rejected
the directory with the screenshot's "unsupported folder" error. Expected: a
folder path card alongside the draft; removal does not delete source contents;
Send passes a local reference rather than recursively uploading the directory.

The existing reference-card path accepts readable files or directories. Folder
cards show the platform folder icon, basename, folder label and full-path tooltip.
Directories bypass regular-file media probing. Send revalidates existence and
readability; missing targets keep the draft. Copy is negotiated while Move-only
drop actions are refused. The existing item budget, deduplication and ordinary
file behavior remain. No source file is moved/deleted, recursively packed or
uploaded by this path.

Only the generated JSON path appendix escapes `$` as `\u0024`, preserving its
decoded path and preventing a literal filename from becoming a Skill mention.
User text and the ordinary mention grammar are unchanged. Default compatible
Skill roots were committed separately in e65ddc6a; this card does not inline a
Skill body or bypass normal tool authorization.

Owned native Qt event RED initially had4 pass/3 fail for directories. A separate
ordinary dollar-path RED had2 pass/1 fail. Final directory/file26/0/0 covers the
frame/viewport, Copy/Move negotiation, missing-before-send, literal dollar paths,
draft/removal/source bytes, bounded probes and large document references. The
obsolete old directory-rejection assertion was updated to the requested card
behavior; source-preservation and subsequent budget/lifecycle checks remain.

Root's final receipt is `.cache/core-stream-failure-20261208/final-pass-directory-files.json`,
with Qt text and executable SHA. These are actual Windows Qt drag/drop events,
not a macOS Finder drag or installed customer-package acceptance. Mac desktop
interaction remains subject to the user's no-desktop restriction; no user App
was replaced. The paused bundled Skill draft is not included in this change.
