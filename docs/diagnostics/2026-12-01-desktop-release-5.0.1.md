# Desktop 5.0.1 release closure

The user authorized Windows/macOS GitHub Release publication and selected version 5.0.1. Desktop version is set in CMake only; mobile version metadata is unchanged. Final product source is `5ec41b6481d7e797ca3506f02a9b73886bae058a`, annotated tag object `cfe24033306503e18e65467a1a5a0b963ce5432b`. The independent iOS QR style restoration at c0fa8afd is excluded from these desktop artifacts.

## Source and actual validation

The initial 4e8040fc Windows normal Release build passed in 585.981s. Its native Main suite passed 194 cases with two explicit skips. Native Mac inspection then found an embedded purple SVG and a test bootstrap missing the normal App's palette initialization. Root added an actual raster gray-ink assertion (old SVG RED, corrected SVG GREEN), neutralized the SVG and aligned the formal Main entry with UiPalette/Fusion. All initial packages and failures are preserved separately. Final source/component trees were independently matched on both hosts; unrelated Qt work and consumer overlays were preserved.

Final Windows validation: native Main194/0/2 and native Windows/Fusion AgentPanel186/0; eleven other selected suites passed. The original offscreen AgentPanel run182/4 is retained: three welcome-width data rows and one sent-image preview full-source/pixel check failed. The width rows passed unchanged under native Windows and Fusion, then the complete same binary passed natively. This is split-environment evidence, not an all-green offscreen claim or a reproduced image-failure root cause. Root inspected final native message/settings captures with neutral glyphs and controls.

Windows staging, actual ZIP extraction and statically extracted NSIS payload contain matching 87 application files/37 application PE images with zero missing dependencies. Three System32-only PATH/fresh-profile smokes passed as version5.0.1, PIDs60100/64720/13528, App SHA256 `ed5506f6603458d2741f7dbec891bf09a11cc7f55b578e6203bcc4f7f94fca15`. Three actual packaged ONNX Runtime owned OCR checks, seven embedded model/notice resources, five packaged model pins and six canonical skills passed. App/Setup are unsigned; Setup was never executed as an installer. Its numeric/display version fields are 5.0.1.0 and 5.0.1-5ec41b64.

Final Mac normal App/Main resource increment passed in80.124s; Cocoa binding raster/nav/tray checks11/0 in6.782s, with actual message/settings images inspected. Unaffected Markdown35/renderer21/task13/zoom21 checks remain explicitly attributed to the preceding4e candidate. Its original offscreen Main187/2/7 and same-binary Cocoa tray4/0 are retained, not relabeled as a fully green final Main suite. Final stage/actual ZIP/read-only mounted DMG copies passed inventory, strict signing, dependency and isolated bare-PATH/deny-network startup checks. Target14.4 passed84 static inputs/5096 declarations and25 dynamic images. Mac App SHA256 `3d506f9646d98908138edbb3d7c08ab87faf678f0db2ec215953915fa3f83155`, text SHA256 `b6595748ea5ee3d9a28b5baf1eab98e2af47ff61364e290dc56d6363bdae8cf6`, normal/package text equal. Ad-hoc signed, not notarized; macOS27.2 arm64 was run, older systems/Intel were not. The historical rapid repeated HDR fullscreen failure remains unclosed.

## Transport and publication gates

Mac direct upload attempts through gh, HTTP1.1, system curl, the existing system proxy and an installed OpenSSL/TLS1.2 curl failed before creating an asset. Original failure receipts were preserved; no TLS authentication was disabled. A single whole-DMG native IM message also failed without a reason field. Root did not infer an unsupported file-size limit from that state.

Root reverified exact public4.0.4 DMG/ZIP bases. Mac generated forward-only Git binary deltas, locally proved restoration, then sent a2MiB and8MiB pilot followed by bounded small batches (at most four in flight). Root independently received and hashed15 ZIP pieces and27 DMG pieces, checked each complete compressed delta SHA, and restored the exact original final archives. Whole archive SHA256 values match the pre-transport frozen contract. No archive was repackaged or resigned. Root uploaded those original bytes through the working Windows GitHub path.

The initial empty draft/tag was corrected to the final source using an exact old-object lease; all prior public tags/releases were preserved. GitHub's draft tag_name changed to an untagged value during rebinding; the Mac preflight rejected upload. Root explicitly corrected tag_name=v5.0.1, read it back, and only then reopened upload. No wrong-source binary was uploaded.

GitHub release ID464184940 was published as the normal latest release at `2026-12-01T03:28:17Z`: [MaiChat 5.0.1](https://github.com/wanhongqing123/MaiChat/releases/tag/v5.0.1). Anonymous tag/latest APIs and all eight original download URLs returned the expected public state; four metadata bodies were compared byte-for-byte. Root downloaded both complete Mac archives from the draft and independently verified ZIP inventory, version, executable/text hashes, 25 arm64 images with minimum targets <=14.4, six canonical skills and five model pins. Mounted-DMG runtime/signature checks remain the Mac collaborator's evidence. All 20 previous public release asset identities and prior tag objects were checked unchanged.

| Binary attachment | Bytes | SHA256 |
| --- | ---: | --- |
| MaiChat-win64-v5.0.1-20261201-5ec41b64.zip | 262032285 | `8fdbaa9c863e6d14a2546e4bc67424cf6f577c97d0b65df5f9bd9c39f20c061f` |
| MaiChat-Setup-win64-v5.0.1-5ec41b64.exe | 220621426 | `69e59ba8e32be3bb7c44b44e65238eb0dec24d6bf4e6679aad3717daf7540b3e` |
| MaiChat-macos-arm64-v5.0.1-20261201-5ec41b648.dmg | 234619122 | `19da9d90bae82e536df0f07adf288d8af4ef658ce1977e000c2d57563a1aaf94` |
| MaiChat-macos-arm64-v5.0.1-20261201-5ec41b648.zip | 235115985 | `4c3792ffa9120672ad1af46a76ee426cb0b1828aa3cac97dfc5dbaf96e023288` |

The other four attachments are the two platform manifests and two SHA256SUMS files. Detailed immutable source manifests, original failures, receiver maps, archive-restoration receipts and final publication/download evidence are under `.cache/release-5.0.1-20261201/`. The tag remains at5ec even when this delivery documentation is committed afterward.

No existing desktop application was replaced, no user database/container was audited or cleared, no backend was deployed and no paid model request was used for release acceptance. The separate iOS979 candidate remains uninstalled while the paired phone tunnel is unavailable; the already installed phone version is d4/4.0.4-239.
