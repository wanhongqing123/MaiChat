# Windows divider checkpoint runtime verification

2026-12-11, Windows x64, exact source `a55b904ffb22e73d43acfa7c94a27caa1f41397a`. This follows the earlier static review and is independent Windows execution. New tool-run aggregation and Core freshness/prewarming remain separate uncommitted work; these results do not cover them.

## Scope and actual runs

Reused `.cache/r311/src` / `build-msvc`, normal Release/OFF/OFF. App and six test targets build/link/deployment exit0 (50.583s). No product edits, version change, packaging, publication or user App replacement. Preserved unrelated root Skill and Qt modifications.

| Requested Windows-platform group | Actual QTest totals |
| --- | --- |
| Complete shared Row |59 pass /0 fail /2 skip|
| Complete MarkdownView |38 pass /0 fail /1 skip|
| Actual Local/Remote shared Row fixture |7 pass /0 fail|
| Complete Remote automatic history |9 pass /0 fail|
| Local selected cold/cache/pending-page/scroll/clear cases |12 pass /0 fail|
| MainWindow divider/folded-entry/sparse/anchor/paint/media focus |12 pass /0 fail|

Counts include setup/cleanup. Local `coldHistoryBatchSwitchDoesNotLeakAndCachedPageResumes` completed; no teardown crash in this run. This does not retroactively erase the author's original139/LLDB evidence.

Native-platform file-reference clipboard cases explicitly require the offscreen clipboard and skipped before accessing the real clipboard. Same binary, targeted offscreen reruns: Row `localFileReferenceCopiesAreExplicitAndExpireOnRebind`3/0; MarkdownView `localFileReferenceMenuRejectsRestoredPageCommands`3/0. The other Row skip remains the existing opt-in file-reference rendering capture. Keep these separate from full native totals; do not rewrite as a first-pass60/0/1 or39/0.

Viewed `windows-shots/local-creator.png`, `remote-creator.png`, `ordinary-im.png`: first source message has no separator, next source message has the matching full-row line/inset. Actual pixel assertions require more than80% top-line coverage. These are owned fixture windows and values, not real customer chat/screens. No paid model, normal clipboard, account data or user window control.

## Evidence and limits

Receipts/source pin/logs/images: `.cache/divider-review-20261210/`; raw build/test receipts `.cache/core-stream-failure-20261208/divider-a55-*`. The earlier static-review JSON remains historical and correctly says no Windows execution at that time; this later record adds execution rather than rewriting it.

Final binary SHA256: Row `1aa774294395e521126099e231ef068130d0720abbc2f16b3c58b3759e0f4d97`; MarkdownView `a640b92fce0be7effc4c1bca45c67658317ea47ff411471e6af82f7074245b13`; shared Creator `72601aec95e1eaef14bf96b6b594a0dce3ee3a7658489f66e6318c710e594441`; Local session `baef9e74df1f6a3cae6690c8cb565a7fedb420e1e3e7df34e4158a6b2acc6353`; Remote history `08f8e3e3f52c9bd62aee45e5bbcc8f60d6597be6929aa4d6697e6d825902e21b`; MainWindow `0be0bd301998ce30b65f9ae6988b6cd49031c4ece098557607a6349f99b0a0ea`.

No new package is released for this divider-only checkpoint. Published5.0.9 seven assets/tag remain unchanged. Mac native GUI acceptance, new six-tool grouping,100–150 bounded preparation, Core fence and customer installed-App behavior are not established by these tests.
