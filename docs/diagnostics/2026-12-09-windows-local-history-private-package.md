# Windows local-only IM history private package

2026-12-09, source `fd6b17fc6f6aeb7942bcf24e38bf0c57723233c9`.
This source is published on main, merged with iOS 254 at `009ec9a81452`.
Only normal IM history reads changed; realtime delivery and durable writes remain.

The owned consumer first used a8ef plus twelve explicitly frozen overlays. Before
packaging, all overwritten bytes were backed up and compared with the committed
fd6 source, allowing only CRLF/LF normalization. The consumer fast-forwarded to
fd6, tracked source was clean, and the existing unrelated Qt checkout was preserved.
Normal Release OFF/OFF rebuilt successfully with no project injection hook.

Artifact directory: `.cache/local-only-history-20261209/private-package-fd6/`.

- ZIP `MaiChat-win64-v5.0.6-20261209-fd6b17fc.zip`, 237599861 bytes,
  SHA256 `1d521a0f67958bce38a7d6a5f8b3c299dbc4af188b4feab7fad951ae61e2ae5c`.
- EXE 191702016 bytes,
  SHA256 `8311f12a663360cb25f422a1843c104580ea73e5e52f553acffa5065ee7c90d4`.
- ZIP CRC passed, and every extracted file matched the complete staging inventory.
- Both staging and actual ZIP extraction ran `--smoke` successfully from fresh
  profiles and a PATH containing only Windows/System32. Owned native MaiChat
  windows appeared, exited zero, and had no system missing-DLL dialog.
- Full manifest, inventory, source guards, dependency/package logs and both smoke
  receipts are retained as `verified-private-package.json` beside the ZIP.

Detailed RED/GREEN, full tests and the actual owned MainWindow screenshot are in
`2026-12-09-qt-local-only-im-history.md`. No complete tests were silently rerun to
erase first failures. Packaging did not run real model requests or read normal IM
accounts. The Windows user process was not stopped, replaced or restarted; its
previous a8ef identity remains the last installed receipt. This is a verified
private candidate, not a new public release. Public 5.0.6 assets are unchanged.
