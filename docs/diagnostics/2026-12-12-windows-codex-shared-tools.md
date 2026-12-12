# Windows verification of the 14 approved shared tools

## Source and operation

2026-12-12, Windows 11 x64, MSVC 14.44, C++ Release/OFFOFF and Rust
1.99.1 optimized release, offline/locked, using existing
`.cache/r311/build-msvc` and its `codex-native` cache.
Consumed main `3bf180dbdf2bd923b86903a758d7f1323dba3b0d`, including
feature `f49f3a0bf`; CodexAgent is pinned to
`ef8e9266a6f3aa1a9aec98bea436a08d31b85531`.
Final compiled and packaged product is
`a71d87f1f1788d040adbfaf6152366d51dc20b24`, with no tracked source diff.

The intended operation is to open a Codex conversation through the existing
Creator entry, use the current MaiChat account's approved IM queries/sends and
cloud list/search/folders/download/upload tools, and retain the original tool
instances and upload state. Sends, replies and uploads require a live one-use
approval. Reject, Stop and account revocation must not start a pending write.
An upload's accepted/task ID means queued, not completed. No other shared
tools were enabled by this checkpoint.

## Independent review and correction

Reviewed exact exports, original Core dynamic waiter and turn/call binding,
native-generated one-use approval identity, cancellation, account-service
revocation, worker/result budgets and shared registry ownership. Busy result
submission retries do not execute a tool twice. Original Codex tools and generic
MCP remain separate from these 14 explicitly enabled host tools.

One reproducible P2 was corrected in `a71d87f1f`: an approved original IM
send/reply already queued for the application thread could still execute after
Stop or service revocation. Four negative controls failed against the original
product while both live positive controls passed. The UI callback now checks
the original cancellation token and captured account query generation before
performing the operation. The same controls pass; details and first failures
are in [the cancellation record](2026-12-12-codex-shared-tool-ui-cancel.md).

## Actual Windows checks

| Check | Result | Evidence boundary |
| --- | --- | --- |
| Normal App build, deploy and PE imports | Exit 0; 5 binaries / 157 imports | Final product `a71d87f1f` |
| New native shared-tool suite | 30/0/0, 17940 ms | Actual newly built Windows DLL/helper; exact 14 model→original tool→model loops plus admission, reject, Stop, revoke, owner change, reopen, truncation and six queued-write rows |
| Existing native host suite | 17/0/0, 10212 ms | Actual Windows DLL/helper; owned loopback only |
| Original IM tools | 33/0/0, 12377 ms | Includes database paging and existing controls; original assertions retained |
| SourceView | 16/0/0 | Integrated source; requested page restored before inactive cache eviction |
| Three-source common protocol/Row | 3/0/0 | Integrated source; actual source projections |
| MainWindow menu, retained page and account change | 5/0/0, 1177 ms | Final committed C++ input |
| Portable C++ component | 5 controls, CTest 1/1 | Existing standalone component cache, bare Windows PATH; no Qt/MaiAgent instance |
| Original cloud contract + local TLS lifecycle | CTest 2/2, exit 0, 23.69 s | Original final executable, owned TLS auth/OSS; actual transfer, listing, download, pause/resume/cancel |
| Staged native DLL + real qwindows approval button | 3/0/0, 1277 ms | Actual hit-tested click on original tool Row; screenshot viewed |
| Staging and actual ZIP extraction smoke | Both exit 0 | Bare Windows PATH, qwindows, zero visible owned windows; private logs/settings, no account restore |

Qt totals include setup/cleanup. No native cases were skipped. SourceView and
protocol runs used the integrated parent; their product sources are unchanged
by the cancellation checkpoint. All model requests used owned local fake
suppliers and synthetic credentials. Cloud bytes used the owned TLS fixture,
not an actual user's cloud account.

The cloud fixture's first attempt lacked the existing OpenSSL CLI on PATH.
After adding the already installed Git OpenSSL to that test process only, the
deep owned profile exposed a checkpoint file-write failure. Owned HTTP tracing
showed session creation followed by reservation cleanup before any part sign;
the local error was a file error. Shortening only the owned test profile made
the unchanged original assertions pass. Temporary diagnostic product/test
edits were removed before the final normal build and TLS run. Long Windows
checkpoint paths are not claimed fixed by this source integration. Those
environment/path failures and diagnostic logs remain available.

## Private candidate identity

| File | Bytes | SHA256 |
| --- | ---: | --- |
| `maichat.exe` | 192146944 | `ee3be5bc525a78fdf7d42696165f26772ceffcc480eef5932a6f809784d94617` |
| `codex_maichat_agent.dll` | 181612032 | `19b2485533ba4223434a33d976ca7f27768726f96d087635c1375faa26e7be19` |
| `maichat-codex-helper.exe` | 23621632 | `5dc94d47fdcb386bb6fbb2405eadc5afde30597af13b9ce3d74cf5c43f94c251` |

Private archive:
`.cache/windows-codex-20261212/package-shared-tools-a71/MaiChat-win64-v5.0.9-20261212-a71d87f1f.zip`,
331738208 bytes, SHA256
`e79fa715eb5109c9d4c75d61347b3fc5c076b79dafd41dbd05fc61cc66c56252`.
The App, DLL, helper and four Codex license/notice records match the build,
staging and real ZIP extraction byte for byte. Extraction also passed the
5-binary / 157-import PE check. The ZIP remains a private validation candidate;
it does not replace the public 5.0.9 release.

Receipts, first failures and viewed screenshot are retained under
`.cache/windows-codex-20261212/` and
`.cache/core-stream-failure-20261208/shared-tools-*`. The native release build
receipt is `native-shared-tools-ef8.json`; normal build receipt is
`shared-tools-normal-app-a71.json`; package manifest is
`package-shared-tools-a71.json`; smoke receipts are `smoke-shared-tools-stage.json`
and `smoke-shared-tools-zip.json`.

## Limits

No user App was stopped, installed or restarted; no actual user account,
chat, cloud object, clipboard, paid model request, version, tag or public asset
was changed. The viewed UI is a real Windows fixture using the staged native
library, not the user's logged-in desktop. macOS/iOS/Android acceptance and the
overall IM/Creator scrolling latency problem are not closed by these checks.
No messages were sent to the Mac collaborator.
