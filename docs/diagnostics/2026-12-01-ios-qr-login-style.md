# iOS computer-login confirmation style restoration

Date: 2026-12-01. The user explicitly requested restoring the previous appearance of the scan-to-confirm computer-login page and its approval-complete page. The supplied completion image shows a black prominent button with no visible label. Do not copy or publish any real challenge/verification code from the confirmation image.

## Reproduction and expected result

Open a valid owned scan confirmation, then inspect its confirmation control and the approval-complete state. Restore the earlier local blue device/action accents, pale-blue icon surface, green success mark and system grouped background. The primary controls must have explicit white labels/spinner on blue in both themes. Existing close, reject, rescan, expiration and login-decision behavior remain unchanged. Use owned UI fixtures; do not approve a real computer login to test paint.

## Source evidence and scope

Only `MaiChat/ios/MaiChat/MaiChat/Settings/DesktopLoginScanView.swift` changes. Root matched its 5ec baseline (19,707 bytes, SHA256 `5e5b6b7ab16612da4363346b9d35f9986de4397ae56ad3abb6abd8adc5244258`) and the historical pre-neutral source at `a9f0fbc4c^` against actual Git bytes. Proposed post: 19,832 bytes, SHA256 `76d24de6e9abf632889a28977780cda9b82f14328740274461d26b107a1fd6af`. Root reviewed the paint-only patch and verified the entire `loadRequest`-and-later action/security tail byte-equal. Explicit label foreground prevents inherited root text color from making a filled control unreadable. No global palette, generated token, API, challenge, scanner/camera or navigation logic change.

The reviewed proposal ZIP SHA256 is `f293dd3e824fabac6577a3635848ce43b667e16abac8edaf133b4e8fc52a6146`. Local proposal and receipt evidence are under `.cache/ios-login-style-20261201/`.

## Verification boundary

The owned confirmation/completion light/dark UI slot passed in 38.197s, including white-label contrast and local cancel/close guards. Root inspected the forwarded light confirmation/completion images; Mac separately reported inspection of both themes. No approval API was called, so this is style/UI evidence rather than login-protocol acceptance. Temporary support/test source was restored and touched; the final ordinary simulator build passed in 27.951s. Actual Debug dylib SHA256 `1e9aba67ff6ba814b6b916b6df526d2f2da1b59cd1b158fc20c2098b2704ea8d`; formal UI binary SHA256 `43ed7244b4e254a6c63c883d0ef5435d7474368c186491c1f0faa3c006337a9b`; private host strings absent. Root verified all seven safe-proof members and the final product-source hash.

This independent iOS follow-up is excluded from the frozen Desktop 5.0.1 source/tag `5ec41b64`. The initial979 signed candidate was not installed when the paired-phone tunnel was unavailable; that candidate and the earlier d4 rollback remain preserved.

After connectivity returned and the user explicitly requested physical-device installation, source `197fc9f3e9d461b0889a3233541aa881f300b943` (iOS/Core/Network trees identical to c0) was rebuilt normally and installed over the same bundle. The candidate includes979 white attachment tiles and this QR restore. Strict signature verification and install/launch passed; PID15483 was observed alive twice on the new bundle path. This closes installation/ordinary-startup delivery, not a fresh device UI or real-login protocol acceptance. See the [physical-device installation record](2026-12-01-ios-current-device-install.md). Navigation was not changed by that candidate; the later top/bottom navigation request is separate.
