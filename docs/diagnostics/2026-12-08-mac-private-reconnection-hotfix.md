# macOS private model-reconnection hotfix candidate

2026-12-08, macOS arm64. Product source frozen at `a9857208f9db410f9601de33f4c176c0eb410062`
(tree `771ed189a4a7b1c36224b0b8db8d9318cfbaf4a4`), with a clean tracked worktree throughout build and
packaging. Ordinary IM background-history work is preserved separately in an
owned stash; unfinished Creator history, directory/Skill work and the proposed
200 ms jitter policy are excluded.

## Reproduction and expected behavior

The installed 5.0.6 App repeatedly showed `curl: SSL connect error` in Creator;
the user had to type Continue manually. A separate receive-error screenshot
showed CURL56. Passive bounded error-reference reads confirmed both error
classes in stored failed turns. They did not expose actual HTTP attempt counts,
provider status or the underlying TLS/network cause. Turn elapsed time is not an
HTTP attempt count. The installed executable matches official source bc6519ad.

Expected: transient TLS35 follows the existing bounded recovery budget; the
current session shows typed reconnection progress; Stop remains available;
previous tool effects and the original user message are retained once. Terminal
failure remains possible when recovery is exhausted. Certificate error60 must
remain nonretryable. This package does not claim to repair the underlying network.

## Source and validation

The candidate combines b22e4038 bounded TLS35 recovery and optional structured
Core retry status with fdca5ee5 Desktop Controller/Panel presentation. Desktop
uses Core's typed scalars, not parsing English detail and not a second retry
loop. The existing default 250 ms policy is retained. Core's MaiAgent subtree
is byte-identical to b22 (`40f0bbc484b9d7d627861aa5bd3b3ed8809537e5`).

The existing Release build directory was reused with fake-client OFF, local
preview OFF and deployment target14.4. `maichat` and the new Creator retry UI
target both compiled successfully. The latter was not executed on Mac because
it shows windows and captures the screen. The clean Windows source fixture
receipt is8/0/0; that is not Mac native interface acceptance.

Mac loopback/CLI evidence remains in
`.cache/model-receive-errors-20261208/core-cli/acceptance-summary.json`:
initial eight Core suites produced six passes and two temporary-path fixture
failures. The same two binaries passed when TMPDIR used the canonical spelling
of the same physical directory; no source/assertion changed. Preserve those
initial failures. TLS retry, retry-domain and stream-recovery selectors passed.
Native Markdown C suites passed plain and sanitizer runs6/6. No paid provider
request was sent for verification.

## Private artifact

- ZIP: `.cache/mac-network-hotfix-20261208/MaiChat-macos-arm64-hotfix-a9857208.zip`
- ZIP size: 235269222 bytes
- ZIP SHA-256: `87894c0e86dc6dedc6a0934798accc69d325518fac0e0858dfb7f751d55695ec`
- Executable SHA-256: `a8510dcc6306e75d5c4fd630b7f54b81825ca6b8f83129b2af453945e9e7c732`
- Bundle remains5.0.6, private source-qualified hotfix; no public release update.
- Minimum macOS14.4; ad-hoc signed, no Developer ID or notarization.
- Strict deep signature checks pass for staged and ZIP-extracted copies.
- All470 inventory entries match after extraction, including file bytes, modes
  and symlinks. ZIP CRC passed. All26 Mach-O dependency checks passed; one vendor
  auxiliary driver is explicitly listed. App load images have minOS <=14.4.
- Six canonical embedded Skills and five pinned ONNX model hashes match. The
  packaged ORT1.26.0 created five CPU sessions from each copy; no inference ran.

Full machine-readable manifests and retained build/package/check logs are under
`.cache/mac-network-hotfix-20261208/`. These are background/static/CLI checks.
Native startup `--smoke`, foreground screenshots and live reconnection UI on Mac
were deliberately not run under the user's explicit no-desktop restriction.

## Installed state and retention

The installed `/Applications/MaiChat.app` executable hash before and after is
`13c74d4dab472c1ecbda8bf4ff711757e87f7630bae40792820115811b428acb`. It has not been stopped, replaced or
launched by this work. Passive process identity at final verification:
14910.
The private hotfix is not installed. Official v5.0.6 assets were not modified or
republished. Installation/restart and native acceptance remain a separate final
step when the user permits interruption.

Retain the final ZIP, staged App, manifests, logs and owned IM stash across turns
for delivery and follow-up verification. The superseded core-only staged App
can be removed after final artifact verification; its evidence remains retained.
