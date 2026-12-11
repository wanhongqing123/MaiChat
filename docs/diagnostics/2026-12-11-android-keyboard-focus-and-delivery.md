# Android keyboard controls: focus admission and unchanged IME boundary

2026-12-11, owned PKD130/Android15/API35. Retain the earlier default-IME failure; this run updates actual evidence without changing Android product or test assertions.

Normal installed App remains4.0.4/302 Release SHA `79c8fb973265e910c1394e45617a075fb0656baa55919ba70951c4ebe119b2b5`. Isolated301 host SHA `9b6549c6b51016d981c52293b2ab006b02e257170104b34e826ba445512353c0`. Used existing frozen r24 test APK SHA `48a72baf46f63d75369a2ba4ee4dd116f78ae0984d4d57029c8ac108b1cf8c9a`, not rebuilt or relabeled as current HEAD. Existing test package SHA `aec6409e3051a0ae19b6d0a05d808600a335e43a20fcaad60721e42049b3a0d5` was backed up and restored after each run. All three installed package hashes verified restored; no normal account/chat/clipboard was read.

## Initial failure and diagnosis

First six controls all failed setup `Owned debug window focus`; no key/navigation assertion executed. Result JSONs all report case=setup, not six functional regressions. Device was awake, physical display ON, keyguard not showing/input not restricted. A focused single existing case plus owned-window metadata showed the debug Activity on display0, visible/ready/surface present, but still no window focus. Display focus metadata identified the system `NotificationShade` as current input owner, not an invisible product body.

Only system window class/package tokens and owned test-window metadata were retained, without notification text, real app screenshots or user content. Collapsed the shade using `cmd statusbar collapse`; did not dismiss/read notifications, change IME, unlock a device, accept permission dialogs or stop a normal App. Original6-failure run and two single-case focus probes retained.

## Same controls after preparing focus

Unmodified formal runner, SHA `c1d716bd00b4bd5a98ee03ea8b80bea005ca53364b0c82843c721b5138fd52fa`, same frozen test APK and same product APKs:

- Six controls actually6pass/0fail/0skip, all six owned result JSONs `assertionsPassed=true`: passive remeasure, explicit rectangle, changed selection, descendant accessibility, public Window component DPAD, owned non-IME system broker. Runner total30.773s includes install/evidence operations, not just UI execution time. Viewed the actual non-IME link-selection and passive-layout PNGs.
- Explicit default-IME diagnostic actually0pass/1fail,23.458s runner total. Baseline UiAutomation DOWN/UP both accepted; actual Window.Callback DOWN0/UP1. Original hard receipt/navigation assertions stay unchanged. This reproduces the prior input-delivery boundary after resolving focus, not a new success or skipped test.

The non-IME positive control is not default-IME/physical-keyboard acceptance. The earlier pre-IME to post-IME localization is not expanded into a claim about the vendor IME's unobserved finished callback. No workaround added to production to fake delivery. Input-device metadata lists external nonalphabetic `uinput_nav` and a virtual alphabetic device; it is not proof that a physical external keyboard was exercised.

## Evidence and retention

`.cache/android-keyboard-20261211/` contains identity guards, original test APK for rollback, raw initial failures, focus probes, shade preparation receipt, both final modes, only owned PNG/JSON evidence and final package-restoration receipt. Copies of the r24 input APK and the original test APK are retained specifically for the next controlled IME/physical-driver comparison; no new product artifact exists. Original failed assertions are not overwritten. Product implementation and published5.0.9 assets unchanged; extra-keyboard acceptance remains incomplete.
