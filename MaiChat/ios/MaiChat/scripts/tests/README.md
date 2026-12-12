# Owned in-process Codex UI verification

Start the existing local account and cloud TLS services, then this owned
Responses supplier. They bind only loopback, use owned fixtures and never call a
paid model or production IM/OSS. No new dependencies are installed.

```sh
node services/auth/session-sync-ui-fixture.js
python3 MaiChat/ios/MaiChat/scripts/cloud-drive-ui-fixture.py
MAICHAT_CODEX_TEST_EVIDENCE_DIR=<owned-cache> \
  python3 MaiChat/ios/MaiChat/scripts/tests/codex-mobile-fixture.py
```

Run the ordinary `MaiChat` scheme's `MaiChatUITests/CodexMobileUITests` using the
existing simulator/build cache. Build the workspace (including existing Pods),
arm64/iOS16+, with simulator ad-hoc signing enabled. Point
`MAICHAT_CODEX_CARGO_TARGET_DIR` at the existing Rust target cache and
`MAICHAT_MOBILE_AGENT_BUILD_DIR` at the existing simulator CMake cache. Do not
open or replace a user's running desktop App. Deployment target16 must also be
passed when an installed SDK rejects the pinned Pods' obsolete minimums.

The tests launch only the explicit `--ai-ui-test --owned-codex-mobile-ui-test`
fixture, with unique owned account/storage IDs, a real embedded native engine,
the original shared message renderer and ordinary tool implementations. The
fixture's extra admission gates are Debug+simulator-only. Normal Release has
no alternate credentials, loopback supplier or fixture UI path.

Controls cover native input receipts and history reopen, the14-name host tool
directory, IM queries6/sends3, original live approvals, Stop before approval and
Stop after file preparation/before SDK dispatch, and cloud tools5 through the
existing shared TLS/file core. An accepted upload remains distinct from ready;
the fixture observes its actual transfer state before subsequent reads.
Original failures and retries must be recorded separately. Inspect screenshots
and recordings; test counts alone are not an interface or device acceptance.
