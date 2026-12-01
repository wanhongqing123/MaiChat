# Android UI alignment and physical updates

UI delta: `912aa1df`; hide missing/stale context placeholders: `fc7ca875`. The user's reference is installed iOS254. Owned reference archive `aa06f7ad8a0e1a18203419a67acb8a0681973c2c467cebfe3c9e17cd4aecc3ac` was checked against its manifest; image stages are labeled and current source is authoritative. Real user photos and conversation contents are not fixtures.

Changes are local presentation: plain navigation buttons, flat settings groups/contact rows, neutral Cloud page with dedicated blue quota/card roles, outline IM speaker, white attachment tiles, separate accessible Plus/Send targets, normal profile typography and blue profile actions. IM remote-diagnostics More was removed while remote desktop remains. Typing preserves the attachment entry and original draft. Missing or invalid context measurements no longer occupy a waiting row; genuine counts, read errors and Core percentage semantics remain intact.

Validation:

- Five owned JVM suites: 12 passed, 0 failed. They cover scoped Cloud/nav roles, attachment dispatch/disabled state, actual composer layout and draft access, main navigation and contact grouping.
- Context usage cases: 8 passed, 0 failed, including missing/stale visibility and measured zero.
- Twenty first-candidate light/dark production-Java widget frames inspected in an owned emulator. Four focused second-candidate Contacts/Profile hardware captures verified the blue Copy action and hidden UNKNOWN capsules. Hardware captures confirmed rounded avatars; square corners in software `decor.draw` were a capture limitation and caused no product change.
- These component QA hosts omit JNI/model payloads and do not run the SDK/auth lifecycle. They are not ordinary native acceptance. Chat-header native/controller coverage is excluded from that fixture. No real account, Cloud or model request was made by the fixture.
- Full ordinary APKs retained both ARM ABIs, all native-library entries/model payloads and six committed embedded Skills. The unfinished shared Skill WIP was byte-preserved around the build and excluded from native resources.

Physical device: PKD130, Android15, arm64-v8a, 4KiB pages. The original installed version286 APK was preserved before replacement, SHA `371143e207a3ce1a3b1420bd3abbfc52d0644a1145ecec4fad139904459551b4`. Its signer matched the candidates. All updates used `install -r`; no main-App uninstall or data clear occurred.

| Candidate | APK SHA-256 | Installation | Ordinary startup | Process checks |
| --- | --- | --- | --- | --- |
| 4.0.4(289) | `64fbdb5f85e1959dcd0d8192a07567dbd5e63792e84d83c90085e8861f98b880` | 58.153s, exit0 | 2.245s, exit0 | PID30155 after3s and5s |
| 4.0.4(290), placeholder hidden | `45cd28b0f5acf11bba84bda9a37d2b062a2b26b8b073c0428132bcfb388fd737` | 58.412s, exit0 | 2.224s, exit0 | PID13529 after3s and5s |

Both installed base.apk hashes were independently checked on-device against the complete original APKs. Version290 is the latest physical update at this checkpoint. This proves installation/package identity/startup, not every real-account workflow. User manual UI review remains separate.

The existing playback candidate sources were retained as explicit preexisting overlays, not newly completed or silently reverted by UI work. The earlier four physical scrub-driver failures remain recorded: three hard-coded held-time assertions and one player-open assertion. A corresponding paused decoded marker was observed at5.760s; this is not an all-green seek/reversal result.

An auxiliary instrumentation package was briefly installed for that earlier scrub test, then removed after the user questioned the installer. It was not used for updates289/290. Private receipts, exact source-input hashes, original failed results and owned frames are in `.cache/android-device-install-20261201/` and `.cache/android-ios-ui-align-20261201/`. The initial real-conversation startup capture was removed; controlled fixture evidence was preserved. No real user data is included in this document or public artifacts.
