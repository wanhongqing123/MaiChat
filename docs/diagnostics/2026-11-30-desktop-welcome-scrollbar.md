# Desktop welcome-page scrollbar

The user annotated the right edge of the actual Windows task-entry preview.
The marked object was the welcome list's scrollbar line/arrow button, not a new
task icon. At baseline `475acdc4`, WelcomeView's separate QScrollArea only styled
its background/border, whereas MarkdownView already styled its scrollbar. The
owned header-provider capture reproducibly showed the native boxed arrow/track.

WelcomeView now applies a scoped UiZoom stylesheet using MarkdownTheme's thumb
and hover colors, an 8px rounded thumb and no native line/arrow controls. The
vertical as-needed policy, wheel/drag handling, content and composer layout are
unchanged. This is one UI-only source hunk; no Qt/backend/input changes are used.

Windows normal App/local-panel target build passed with exit0/22.673s, including
deployment/runtime checks. The original header-provider capture and welcome
category/narrow-wrap case passed with exit0/2.117s and exit0/2.362s through the
official test wrapper. Root inspected the same actual panel after the change:
the arrows and black outline are gone, the light thumb remains, and the content
and composer retain their positions. The corrected preview was sent to the user.
No screenshot-only test source or style-mirror test was introduced.

These are owned normal-consumer components, not an installed user App update.
Mac will consume the small source hunk with the subsequently requested Reply
feature, so no redundant old menu/Task suite rerun is implied.
