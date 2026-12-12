# Source page cache admission, Windows, 2026-12-12

The independent Windows control visits five small conversations A/B/C/D/E under
the same backend/account and returns to A within the ten-minute retention age.
Each page has one ordinary body and stays far below the 16MiB estimated budget.
Expected: selecting A restores its original row, while four other pages remain
inactive; the old action lease stays expired. A later sixth conversation must
still evict the oldest inactive page rather than widening the count bound.

On product source `561f09bb9` (doc-only main `31220821d`), an owned temporary
test over the real ConversationSourceView/MarkdownView failed 2/1 including
setup/cleanup: A's QPointer became null immediately in `setSource(A)`.
The source saved outgoing E, then evicted the oldest of A/B/C/D/E before looking
up requested A. PageState destroyed A's widgets before they could be restored.
This was a runtime RED, not a claim based only on cache-policy inspection.

The fix extracts the requested page after account/age pruning and before the
inactive count/byte eviction. The active page is excluded from the inactive
budget. A null incoming source does not consume a retained page. Existing scope
invalidation, action rebinding, field resets and authority reads are unchanged.
The original four-page/16MiB/ten-minute limits are unchanged.

The permanent control preserves A's exact row, confirms its old lease remains
expired and its rebound lease is current, then opens F and verifies B is still
evicted while A/C/D/E survive. The complete Windows owned SourceView suite
passed 16/0/0 on the candidate overlay. Raw receipts/logs are
`codex-win-fifth-page-red` and `codex-win-fifth-page-green` in
`.cache/core-stream-failure-20261208/`; private fixture inputs/backups are in
`.cache/windows-codex-20261212/`. No user account, chat, clipboard or window was
read or controlled. These controls establish widget/cache behavior, not native
Rust acceptance, hardware input latency or closure of all stutter scenarios.

The first normal Windows Rust/App build was interrupted after 1088.5s with
exit1073807364 and no completed native-artifact receipt. Its log remains intact.
Rust release resumed offline/locked in the same Cargo target cache with direct
logging; that ongoing integration work is separate from this cache fix.

Final current-source validation used parent `cc1c01becce312bafc961477110e2062831a9d4e`
and tracked CodexAgent `2e90c3a7af9e4a0f7381d48ca8139559bba34028`. The rebuilt
SourceView suite passed16/0/0, and current native host17/0/0/protocol3/0 were
separate successful runs. The five-conversation RED and sixth-page eviction
control remain in the records. No private test overlay remains in the consumer.
