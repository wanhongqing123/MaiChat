# Creator message separators, 2026-12-10

User-provided paired screenshots: ordinary IM has full-row separators between messages; local Creator has none. Expect same line and spacing for message boundaries in IM/local Creator/remote Creator, no duplicate separator between fragments of one logical message, consistent after prepend/remove/reorder or retained-page restore. No real user window/data/model calls for diagnosis.

Source2703681c6: all three adapters really construct ConversationMessageView, but its border CSS only activates for showMessageDivider=true. Only MainWindow private helper sets that property and10px top inset/repolish; both Creator adapters omit it. Shared row type did not imply fully shared outer presentation. Independent Windows owner confirmed these files have no conflicting WIP; local writer owns the narrow divider work.

Before product changes, augment the actual Local/Remote owned panel fixture with first-row false/next-message true, equal inset and actual painted line pixels. Keep row identity/real source IDs/no legacy footer assertions. A later neutral MarkdownView structure notification must stay free of UI/SDK/Core dependencies and avoid per-text-delta boundary work.

## RED and implementation

Actual owned Local/Remote panel source adapters both failed the second-message divider assertion (2pass setup/cleanup,2fail). They mounted the concrete shared rows, but property was false and no separator was enabled. Common setter now owns the same property,10px scaled inset and repolish used by IM. MainWindow helper delegates to it; both Creator constructors bind the same timeline boundary projection once. Consecutive fragments of the same real logicalMessageId do not gain duplicate separators; passive notices/controls do not fabricate message IDs.

MarkdownView exposes only ordered active-page widgets and a generic itemsChanged topology signal. Add/remove/reorder/take/restore/clear notify; nested batches coalesce at outer end before final layout. Widget-size and text updates do not emit topology. Observers decorate while still inside the outer batch, so their geometry changes join that layout. No low-layer UI/SDK/Core dependency, database/network read, second formatter, action rebind or body reconstruction.

New boundary/lease/selection fixture initially selected the full fragment including time/terminal LF, then inserted text inside that selected string; its non-contiguous expected selection failed. Corrected fixture selects an unchanged interior fragment while its sibling streams, then prepends/removes/reorders the boundary. No selection product behavior was altered. Both initial test failures remain under task cache.

## Cache teardown failure and correction

Extended Local coldHistoryBatchSwitchDoesNotLeakAndCachedPageResumes crashed139. Owned Release LLDB reproduced: AgentChatPanel destructor → Runtime destructor → ConversationState destructor → MarkdownView::PageState destructor → ConversationMessageView/QWidget destructor → QObject setParent_helper sends ChildRemoved → AgentChatPanel::eventFilter reads null runtime at+0x340. Do not attribute this to database or call it a proven preexisting/new field issue without parent execution.

Detach the Local/Remote viewport event filter at each panel destructor entrance, before Runtime and retained widget teardown. This fixes the captured destruction-order defect without changing owner leases or suppressing ordinary live events. Original139 and full stack retained in divider-cache-lldb2.log; same complete Local selected group now11/0.

## Verified checkpoint

Normal reused Release/OFFOFF maichat and related targets build/link/post0. Shared row60pass/0fail/1 original opt-in file-reference capture skip; MarkdownView39/0; actual Local+Remote shared-panel fixture7/0, including second-row painted #ededed top pixels spanning>80% of the row; actual ordinary MainWindow control3/0 with the same inset/painted pixels; expanded MainWindow group19/0. Local cold/pending-page/cache/scroll/clear controls11/0 (7.661s); Remote automatic-history9/0. QtTest counts include setup/cleanup.

Viewed all three owned offscreen images local-creator.png/remote-creator.png/ordinary-im.png: first message has no separator, next source message has same full-row separator. Generic boundary controls cover same-owner text/tool/text fragments, prefix insertion, first-fragment removal, reorder and retained-page restore; original pointers/selection/lease remain and a text/size update emits0 topology signals. Existing audio manual resume/late-warm, history anchor396→396, per-Paint tail, source ABA and footer controls pass. These are owned offscreen checks, not actual user desktop/native Cocoa acceptance. No user window/account/clipboard/model request, version/tag/release asset/installation operation.

## Latest steering retained

User then supplied a new Creator image: six adjacent exec_command/write_stdin cards shown separately, and reported gradual history appearance; requested background preparation of100–150 messages. This is additional active work, not closed by the divider checkpoint. Next phase must separately verify real tool-run grouping/identity and measure local I/O, parse, row construction and layout before bounded prewarming. No claim that separators alone fix grouping or click latency; do not publish a new version for this checkpoint before the expanded scope is ready.
