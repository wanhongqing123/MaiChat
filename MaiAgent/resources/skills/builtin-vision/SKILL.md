---
name: builtin-vision
description: Inspect images, OCR and video-analysis results using the actual platform vision tools.
---

# Image and vision workflows

Start with `tool_help({"arguments":["vision","-h"]})`, then load the selected
tool's exact schema through `tool_search`. Only the tools actually listed are
available here. OpenCV operations are separate typed tools; there is no generic
OpenCV command line or automatic `-h` support on every tool.

Use `view_image` for an accessible image when direct visual inspection can
answer the question. A model must support image inputs; if the tool rejects the
selected model, report the limitation instead of claiming to have seen pixels.
For OCR or geometric measurements, prefer the registered specialized tool and
read its returned confidence/coordinates. Screen capture and local image files
have different permission and path boundaries.

For a complex edit, inspect the input dimensions/orientation and identify the
region or property the user wants changed. Select the narrow operation that
matches it, save to a new output, then inspect the result at a useful scale.
Respect the operation's channel, alpha, mask and coordinate conventions from
its actual schema. Do not substitute detection labels for visual evidence or
pretend a bounding box establishes an object's identity.

For video analysis, use the actual duration/frame timing from ffprobe and the
registered sampling/analysis interface. Explain whether evidence covers selected
frames or the full timeline; a few frames cannot prove nothing happened between
them. Keep source media intact and do not download or upload it unless the
requested tool workflow and permission allow that operation.

If image preparation or analysis fails, preserve the reported error and choose
a supported size/format or another available narrow tool. Never call a paid
provider merely to test whether a local vision feature is working.

## Choose the measurement before transforming

For screenshot differences, use cv_image_compare only if it is registered. Its
size normalization is not spatial registration or HDR/ICC color management.
When same-size screenshots differ by a small translation, use the available
cv_register_translation to estimate shift/confidence first; that result alone
does not warp or save either image. Describe both the measurement and its limits.

For finding a known UI patch, cv_match_template assumes nearly matching scale
and rotation. Use the actual template bounds and returned similarity; it is not
semantic object search. For a photographed page, cv_document_corners can return
found=false; require an actual clear quadrilateral before proposing a perspective
transform. Detection of a corner does not itself produce a corrected document.

When building masks, use a registered cv_threshold_mask with the schema's
threshold method and output_path rules, then inspect its new binary PNG before
passing it to another operation. It is a threshold mask, not a learned semantic
segmentation. Similarly, cv_detect_edges produces a new edge map; contours are
geometric regions and do not establish object or person identities.

## Desktop computer coordinates and observations

When computer is registered, load its actual {method,parameters} schema. Discover
list_windows/list_apps, recover get_window by id (app optional), or launch_app
using a returned app identity/literal executable path. Use the returned
{app,id,title?} window rather than guessing handles. get_window_state accepts
include_screenshot(default true)/include_text(default false), with at least one
true. Its accessibility tree supplies current element/focus/selection/document
facts; images are attached automatically without printing duplicate Base64.

Window x/y and drag coordinates are window-relative logical pixels, not ratios
or whole-display pixels. State width/height are logical bounds; image_pixel_width
and image_pixel_height describe attachment pixels. For measured original pixel
(px,py), convert x=px*width/image_pixel_width and y=py*height/image_pixel_height.
Respect image_coordinates_usable_for_input: unverified mappings require native
elements. Use the current screenshotId for coordinate actions, or element_index
from its current tree. Do not reuse old indices/images after mutations, target
changes or interruption; observe and inspect again. Never repeat uncertain input
before observing its result.

Click uses mouse_button(left/right/middle or l/r/m) and click_count(default1,
rounded positive, max127). press_key supports keysyms/chords; type_text is
literal text into the focused editor. Inputs activate the target; check focus.
Scroll uses native wheel delta units: negativeX left, positiveX right, negativeY
up, positiveY down, with distance depending on platform/settings. set_value uses
element_index/value instead of blind select-all; perform_secondary_action uses
an action actually returned for that element. Secure/password fields require
manual entry. Dispatch is not task completion; inspect the result.

## Advanced owned input

computer_input complements computer instead of aliasing its basic methods.
Use computer get_window_state's exact native_input_binding for window input;
a Sky screenshot ID is not a native snapshot_id. list_displays gives native
display IDs. observe is display-only and needs display_id plus a host workspace;
it returns a PNG and shared snapshot_id. element_window_id chooses an optional
accessibility source; execution_window_id narrows the receiver. Display input
needs an image-capable model and x_ratio/y_ratio in the same native display bounds.

move/mouse_down/up/key_down/up preserve held controls; key_down/up use one physical
key. Ordinary chords/text stay on computer press_key/type_text. Load the actual
input_events typed event/options grammar before batching, and query
input_capabilities/list_keys for real backend support rather than assuming all
native methods work. input_state reports only this caller's synthetic controls.

One session/turn/target owns held input. Release before retargeting and refresh
after mutation, partial dispatch or interruption. reset_inputs neutralizes owned
controls but keeps configuration; release_all tears down this caller's session.
Cleanup/up/reset/release remain usable without new focus/current observation and
cannot release another owner's controls. clear retires observation/input rather
than clearing editor text. minimize/restore need a current window binding;
verify compares expected_text with focused nonsecure text. dry_run validates
without input. Basic click/type/key/drag/scroll/activation stay on computer.

## Standalone display capture

screenshot captures the complete display containing the pointer, with per-call
capture approval. stop ends its capture worker/session without needing workspace
or screenshot approval; it does not release held keys/buttons. Its returned
image_path/type/dimensions/frame_sequence/frame_received_at_ms are observation
data, with native receipt time rather than proof of an earlier source event.
The image supplies no computer display_id/snapshot_id/input token. Observe the
actual input target through computer/computer_input instead of mixing whole-screen,
window, preview and original-pixel coordinates. Deliver that same image file via
the registered presentation tool rather than recapturing through shell scripts.
