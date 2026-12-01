# Application popup outlines

2026-12-01, Windows11 x64, native Qt6.12.0/MSVC2022 Release. Root is the sole Desktop product writer. The user extended the previously accepted pale outline to other application popups; this changes popup chrome, not their containing pages, input focus, media backing or protocols. Source base is product7c7e79c1 plus documentation9da157fd/56367683.

## Reproduction and correction

Open message actions, attachment/model/permission menus, common confirmation/input and file/media previews; inspect the actual painted edge, change UI zoom1→2→1 and inspect again. Preserve actions, keyboard/cancel behavior, borrowed ownership, disabled feedback, drafts and owner acknowledgements.

The shared decorator appended a2px `#929292` boundary over several local1px `#dedede` rules. The new ordinary-component pixel regression failed on all five representative surfaces before the change: ActionPopup inner panel, QMenu, AppMessageDialog, AppTextInputDialog and FilePreviewDialog. Afterward their actual straight edge is `#dedede`, with the scaled1px thickness and original white inner surface at each zoom.

Explicit `message`/`dialog` roles now select the light boundary on existing application popup markers. Untagged generic defaults, generated theme contract and global palette/RootTint remain unchanged. Embedded CloudDrive keeps `maichatPopupSurface=false`; its page body receives no popup border. ActionPopup's carrier stays transparent, while only its actual inner panel is marked.

Inventory counts describe declarations, not rendered windows: the Mac inventory contained30 marker declarations, including one false transparent-carrier marker and one conditional CloudDrive marker. Of29 potentially painted declarations, Task's two already had the light role; this change adds27 roles. Three existing conversation menus additionally gain explicit light roles and frameless/translucent presentation, yielding32 potentially painted declarations with explicit roles. Menu actions/callbacks remain unchanged.

Direct media paths bypass the decorator. Video shell color is lightened at its existing2px width to preserve viewport/fullscreen geometry; More, speed and volume menus use1px pale edges. Backing, inverse ink, source pixels, playback and control handlers remain. The already-white image-preview shell is unchanged. Resize grips, icon/delegate strokes and input focus lines are not treated as popup outlines.

## Actual coverage and remaining boundaries

| Category | This round's verification |
| --- | --- |
| ActionPopup, QMenu, confirm, input, file preview | Five actual component rows, pixel color/thickness and1→2→1 zoom; owned captures inspected. UiZoom full suite27 pass/0 fail, including unchanged untagged contract and fixed-dark ink. |
| Local composer/model/permission/message reply and conversation menu |7 pass/0 fail; original actions, attachment path, draft and owner behavior; actual local conversation-menu edge sampled and capture inspected. |
| MainWindow IM plus/binding/message-media menus |7 pass/0 fail; same action/binding/context paths. |
| Remote model/effort/disabled state and owner reply |6 pass/0 fail plus reply3 pass/0 fail; authoritative owner acknowledgement maintained. |
| Common confirm/input, file/PDF/password form |7/0,7/0,25/0,5/0,4/0; cancel/default-danger focus, masking/Return, resizing/grip/Escape, PDF close/loading and owned form behavior retained. |
| Login/add-contact/broadcast/password-change components |41 pass/0 fail/5 skip;7/0;8/0;4/0. Login's five skips are opt-in live health/password/model-key/QR probes; no production probe or real login was run. These component suites do not imply every dialog state was visually inspected. |
| Video and music |Final video group8 pass/0 fail, isolated volume3/0 and music3/0. Actual shell/More/speed/volume edge samples and owned images inspected; volume/mute/keys, paused clock/source generation, owner-close cleanup and fullscreen controls retained. |
| Other marked surfaces: CloudDrive, VideoCircle, camera, RemoteDesktop proxy/consent/device/diagnostics |Source role assignment and normal compilation audited. These were not each independently opened/captured in every state this round; native OS titlebars/frames are outside application QSS. No camera permission, real remote consent or cloud operation was invoked. |
| Qt/system-managed QMessageBox, QInputDialog, QFileDialog, native PDF/system surfaces |Audited separately; not replaced or claimed as individually rendered acceptance. Remote-control passwords/confirmation and reporting/business paths remain untouched. No explicit dark-outline QSS was found at the listed static message/input calls. Native OS framing remains a platform boundary. |

The speed selector's unused native-combo fallback stylesheet is not evidence for its real custom popup; the actual SpeedMenu painter was tested. Existing standalone Cocoa ActionPopup outside-press fixture nonreturn from the prior round remains a recorded boundary; this Windows run is not evidence of a passing Cocoa full suite.

## Retained failures and calibration

Private artifacts are under `.cache/desktop-popup-outlines-20261201/`.

- `red/`: valid old-product five-row pixel RED, actual `#929292` versus expected `#dedede`.
- `candidate1/`: common/local/remote checks passed, but volume's immediate `interacted` assertion failed, including in isolation. No volume edge observation had yet run.
- `volume-baseline/`: the exact7c media source/header paths and original test were restored in the owned consumer; the same immediate assertion failed. Other UI role overlays were present but outside this volume path; this is a controlled media/test comparison, not a claim of a completely old App build.
- Qt6.12's QToolButton private InstantPopup mouse path uses nonblocking popup, whereas public `showMenu()` runs a nested loop. The old test assumed the mouse click had already executed its150ms queued probe. Only the test now waits for that same probe; every keyboard/audio/geometry/close assertion remains.
- `media-final/` is excluded from current-source validation: restoring with copy2 preserved source timestamps older than the old-component build objects, so Ninja reused the baseline media/test program. Source equality alone did not prove recompilation. `media-rebuilt/` touched the four restored owned consumer files, rebuilt normal App and test, and records actual C++ compilation plus the final green results. No product behavior was changed for this calibration.

Normal build/deploy initially passed82.448s for the affected targets; the final media rebuild passed19.144s. PE checks resolved116 imports for3 binaries and Qt plugins. Final staging and actual extracted ZIP both passed bare-PATH `--smoke`, with path/PID/loaded-module identity checks. All84 payload files matched. App SHA256: `514f0e65b0a4a65a6e2812f2ea5a94ef542abf93dfd86da87518afd190a437ee`; private ZIP SHA256: `8b7ba7c9748274d7ffbb721bc838c1899178361e1f80ede641bff9ab06e1c75b`. `package/source-inputs.json` binds final normalized source inputs; the consumer Git HEAD remains5ec and must not be substituted for the exact overlays.

## Mac bounded consumer results

Exact product `7909fe9932ba1c02e46f1d7786f0aef1261f6ad4` subsequently built all17 normal Release targets on macOS27.2 arm64/min14.4, exit0/43.780s. Owned-profile App `--smoke` passed3.364s; App SHA256 `a8e2fd92290cc3adecfa3199676184dbe7205f5d0c4f25f96bbef81ddb27f459`. This is the ordinary build-cache App, not a newly staged Mac distribution.

Passed Cocoa checks: UiZoom27/0 (five actual component edge/thickness rows through1→2→1), confirm7/0, input7/0, file25/0, PDF file validation3/0, local menus7/0, remote configuration6/0, reply3/0, music3/0, Login41/0 with5 live-probe skips, friends7/0 and Broadcast8/0. Windows-only PDF preview/loading-close slots were not compiled on Mac and are not counted as Mac coverage. The video-shell background edge was actually sampled as `#dedede`.

Seven native cases remain failed/unverified: PDF-password3 pass/1 fail (ApplicationInactive precondition), Main menus6/1 (plus-menu return focus), video5/3 (More readiness, volume visible-hit-target/interacted and fullscreen geometry), password change2/2 (active-window preconditions). Volume generated two failure events in one failed case; video totals remain3 failed cases. The video log recorded `frontmost=com.apple.loginwindow`, `active=0`, `space=0`. These foreground prerequisites were not satisfied; without this round's old-source comparison, no blanket claim is made that all failures are non-regressions or solely caused by that condition. No unlock/activation/TCC workaround, product patch or retry to force green was performed. The exact affected slots remain pending once an interactive GUI is available. The known standalone Cocoa outside-press full suite was not run.

Root verified the149,174-byte evidence ZIP SHA256 `63cbc3f6a99035b5c0493d2453b9b47772b7ed79bc605b316f7185c6c836ad37`, all45 internal manifest entries and all30 final source hashes against committed Git blobs. Root inspected all seven selected owned/synthetic images. The detailed [Mac consumer record](2026-12-01-mac-popup-outline-consumer.md) retains pass, fail, skip and foreground evidence separately. This round is not a claim of all-green Mac native acceptance.

No installed application was stopped/replaced, no real model/task/approval was executed, and published5.0.1 assets/tag and the independent iOS candidate remain unchanged.
