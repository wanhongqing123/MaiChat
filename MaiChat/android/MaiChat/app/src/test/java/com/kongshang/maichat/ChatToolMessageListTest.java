// 文件作用：用自有消息验证普通 IM 的规范工具卡折叠、边界、更新及引用定位。
package com.kongshang.maichat;

import static org.junit.Assert.*;
import android.app.Activity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.LinearLayout;
import android.widget.TextView;
import androidx.test.core.app.ApplicationProvider;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.concurrent.atomic.AtomicReference;
import org.json.JSONObject;
import org.junit.After;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.android.controller.ActivityController;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34)
public final class ChatToolMessageListTest {
    private static final String SCOPE = "[\"123\",\"owner\"]";
    private ActivityController<Activity> host;

    // Shared message rows reject clicks after detaching from the window.
    // Exercise the same lifetime as the mounted IM and Creator lists.
    private ChatMessageList mounted(ChatMessageList.Renderer renderer) {
        host = Robolectric.buildActivity(Activity.class).setup();
        ChatMessageList list = new ChatMessageList(host.get(), renderer);
        host.get().setContentView(list);
        return list;
    }
    @After public void closeWindow() {
        if (host != null) host.close();
    }
    private ChatMessageList list() {
        return mounted(message -> {
            TextView text = new TextView(ApplicationProvider.getApplicationContext());
            text.setText(message.text()); text.setHeight(100); return text;
        });
    }
    private ChatMessageList listWithOriginalActions(AtomicReference<String> actionText) {
        return mounted(new ChatMessageList.Renderer() {
            @Override public View messageView(RemoteIMMessage message) {
                return new TextView(ApplicationProvider.getApplicationContext());
            }
            @Override public View toolView(RemoteIMMessage message, RemoteIMToolCard card, RemoteIMToolCardView.State state) {
                LinearLayout shell = new LinearLayout(ApplicationProvider.getApplicationContext());
                shell.addView(new RemoteIMToolCardView(shell.getContext(), card, state));
                // The production bubble's copy/reply/forward entry likewise owns
                // the original message snapshot captured when its shell is bound.
                shell.setOnLongClickListener(ignored -> { actionText.set(message.text()); return true; });
                return shell;
            }
        });
    }
    static RemoteIMMessage card(String id, String task, String phase) throws Exception {
        RemoteIMMessage message = message(id, "运行命令 " + id);
        JSONObject json = new JSONObject().put("schema", "multi-ai-code-tool-card").put("version", 1)
            .put("cardKey", id).put("scopeKey", SCOPE).put("peerId", "peer")
            .put("sourceSessionId", "source").put("threadId", "thread").put("turnId", "turn")
            .put("itemId", id).put("toolType", "commandExecution").put("phase", phase)
            .put("title", "echo " + id).put("output", "output " + id)
            .put("item", new JSONObject().put("id", id).put("type", "commandExecution")
                .put("command", "echo " + id).put("cwd", "/owned"));
        if (!task.isEmpty()) json.put("taskId", task);
        message.setToolCard(SCOPE, json.toString());
        return message;
    }
    static RemoteIMMessage message(String id, String text) {
        return new RemoteIMMessage(id, "remote-" + id, "peer", "owner", text,
            RemoteIMMessage.Direction.INCOMING, RemoteIMMessage.Status.RECEIVED,
            100, null, null, null, null, RemoteIMOrigin.MACHINE);
    }
    private static void update(ChatMessageList list, List<RemoteIMMessage> values) throws Exception {
        list.update(values, null, 0, SCOPE, "owner", "peer");
        layout(list);
    }
    private static void layout(ChatMessageList list) {
        layout(list, 400);
    }
    private static void layout(ChatMessageList list, int width) {
        list.measure(View.MeasureSpec.makeMeasureSpec(width, View.MeasureSpec.EXACTLY),
            View.MeasureSpec.makeMeasureSpec(600, View.MeasureSpec.EXACTLY));
        list.layout(0, 0, width, 600);
    }
    private static TextView text(View root, String fragment) {
        if (root.getVisibility() != View.VISIBLE) return null;
        if (root instanceof TextView && ((TextView) root).getText().toString().contains(fragment)) return (TextView) root;
        if (root instanceof ViewGroup) for (int i = 0; i < ((ViewGroup) root).getChildCount(); i++) {
            TextView found = text(((ViewGroup) root).getChildAt(i), fragment); if (found != null) return found;
        }
        return null;
    }
    @Test public void durationOnlyShellKeepsOneSummaryWithoutSeparateTime() throws Exception {
        RemoteIMMessage message = card("duration", "", "completed");
        JSONObject raw = new JSONObject(message.toolCardJson());
        raw.remove("title"); raw.remove("output");
        raw.put("item", new JSONObject().put("durationMs", 53));
        message.setToolCard(SCOPE, raw.toString());
        ChatMessageList list = listWithOriginalActions(new AtomicReference<>());
        update(list, Arrays.asList(message));
        TextView summary = text(list, "Shell 执行 1 次 · 已完成");
        assertNotNull(summary);
        assertTrue(summary.performClick()); layout(list);
        assertEquals(2, list.getCount());
        TextView title = text(list.getChildAt(1), "Shell");
        assertTrue(title.getContentDescription().toString().contains("已完成 Shell"));
        assertTrue(title.performClick()); layout(list);
        assertNotNull(text(list, "53 毫秒"));
        assertNull(text(list, "参数"));
    }

    @Test public void adjacentCanonicalCardsStartCollapsedAndExpandOriginalMessages() throws Exception {
        ChatMessageList list = list();
        List<RemoteIMMessage> values = Arrays.asList(card("a", "", "completed"), card("b", "", "completed"));
        update(list, values);
        assertEquals("Adjacent canonical tool messages need one collapsed summary", 1, list.getCount());
        TextView summary = text(list, "Shell 执行 2 次 · 已完成"); assertNotNull(summary);
        assertEquals("Shell 执行 2 次 · 已完成", summary.getText().toString());
        assertNull(text(list, "运行命令 a"));
        assertTrue(summary.performClick()); layout(list);
        assertEquals(3, list.getCount());
        assertEquals("a", ((RemoteIMMessage) list.getItemAtPosition(1)).id());
        assertEquals("b", ((RemoteIMMessage) list.getItemAtPosition(2)).id());
    }
    @Test public void singleCanonicalCardStartsCollapsedAndKeepsDisclosureWhenItsRunGrows() throws Exception {
        ChatMessageList list = list();
        RemoteIMMessage first = card("single", "", "running");
        update(list, Arrays.asList(first));
        assertEquals(1, list.getCount());
        TextView summary = text(list, "Shell 执行 1 次 · 运行中");
        assertNotNull("One valid call has the same collapsed summary as a longer run", summary);
        assertEquals("Shell 执行 1 次 · 运行中", summary.getText().toString());
        assertNull(text(list, first.text()));
        assertTrue(summary.performClick()); layout(list);
        assertEquals(2, list.getCount());
        assertEquals(first.id(), ((RemoteIMMessage) list.getItemAtPosition(1)).id());
        long firstStableId = list.getItemIdAtPosition(1);
        update(list, Arrays.asList(card("single", "", "completed"), card("next", "", "completed")));
        assertEquals("Adding a call must keep the user's explicit expanded state", 3, list.getCount());
        assertEquals(firstStableId, list.getItemIdAtPosition(1));
        summary = text(list, "Shell 执行 2 次 · 已完成"); assertNotNull(summary);
        assertTrue(summary.performClick()); layout(list);
        update(list, Arrays.asList(card("single", "", "completed")));
        assertEquals(1, list.getCount());
        assertNotNull(text(list, "Shell 执行 1 次 · 已完成"));
        assertNull(text(list, first.text()));
    }
    @Test public void singleLegacyCardWithoutCompleteGroupIdentityStaysStandalone() throws Exception {
        // These older cards remain displayable, but missing source/turn identity
        // must never grant them a summary or merge them with a neighboring call.
        for (String field : Arrays.asList("sourceSessionId", "threadId", "turnId")) {
            for (String missing : Arrays.asList("", " \t ")) {
                RemoteIMMessage legacy = card("legacy", "", "completed");
                JSONObject json = new JSONObject(legacy.toolCardJson()).put(field, missing);
                legacy.setToolCard(SCOPE, json.toString());
                ChatMessageList list = list(); update(list, Arrays.asList(legacy));
                assertEquals(field, 1, list.getCount());
                RemoteIMMessage shown = (RemoteIMMessage) list.getItemAtPosition(0);
                assertEquals(field, legacy.id(), shown.id());
                assertEquals(field, legacy.toolCardJson(), shown.toolCardJson());
                assertNotNull(field, text(list, legacy.text()));
                assertNull(field, text(list, "Shell 执行 1 次"));
                update(list, Arrays.asList(card("valid-before", "", "completed"), legacy,
                    card("valid-after", "", "completed")));
                assertEquals(field, 3, list.getCount());
                shown = (RemoteIMMessage) list.getItemAtPosition(1);
                assertEquals(field, legacy.id(), shown.id());
                assertEquals(field, legacy.toolCardJson(), shown.toolCardJson());
            }
        }
    }
    @Test public void quoteNavigationRevealsTheOnlyCanonicalCard() throws Exception {
        ChatMessageList list = list(); RemoteIMMessage only = card("only", "", "completed");
        update(list, Arrays.asList(only));
        assertNotNull(text(list, "Shell 执行 1 次 · 已完成"));
        assertNull(text(list, only.text()));
        list.showMessage(only.id()); layout(list);
        assertEquals("Navigating to a hidden singleton reveals its original row", 2, list.getCount());
        RemoteIMMessage shown = (RemoteIMMessage) list.getItemAtPosition(1);
        assertEquals(only.id(), shown.id());
        assertEquals(only.toolCardJson(), shown.toolCardJson());
        assertNotNull(text(list, only.text()));
    }
    @Test public void textMediaApprovalQuoteAndTurnEachBreakTheRun() throws Exception {
        List<RemoteIMMessage> boundaries = new ArrayList<>();
        boundaries.add(message("text", "普通机器正文"));
        RemoteIMMessage image = message("image", "图片").withVideoAttachment(
            new RemoteIMVideoAttachment("/owned/video.mp4", "", 1, 10, 10, 1));
        boundaries.add(image);
        RemoteIMMessage quote = card("quote", "", "completed");
        quote.setQuote(new RemoteIMQuote("remote", "peer", "原消息", "text")); boundaries.add(quote);
        RemoteIMMessage approval = new RemoteIMMessage("approval", "ra", "peer", "owner", "确认",
            RemoteIMMessage.Direction.INCOMING, RemoteIMMessage.Status.RECEIVED, 100,
            null, null, null, null, RemoteIMOrigin.MACHINE,
            new RemoteIMApprovalRequest("approval-owned", Arrays.asList(RemoteIMApprovalAction.APPROVE_ONCE,
                RemoteIMApprovalAction.REJECT)), null);
        boundaries.add(approval);
        for (RemoteIMMessage boundary : boundaries) {
            ChatMessageList list = list(); update(list, Arrays.asList(card("a", "", "completed"), boundary, card("b", "", "completed")));
            assertEquals("Boundary " + boundary.id(), 3, list.getCount());
        }
        RemoteIMMessage turn = card("turn", "", "completed");
        JSONObject json = new JSONObject(turn.toolCardJson()).put("turnId", "other-turn");
        turn.setToolCard(SCOPE, json.toString());
        ChatMessageList list = list(); update(list, Arrays.asList(card("a", "", "completed"), turn));
        assertEquals(2, list.getCount());
    }
    @Test public void malformedOrForeignIdentityNeverCollapsesOrdinaryMessages() throws Exception {
        for (String field : Arrays.asList("scopeKey", "peerId", "sourceSessionId", "threadId", "turnId", "cardKey")) {
            RemoteIMMessage invalid = card("bad", "", "completed");
            JSONObject json = new JSONObject(invalid.toolCardJson()).put(field, "");
            invalid.setToolCard(SCOPE, json.toString());
            ChatMessageList list = list(); update(list, Arrays.asList(card("a", "", "completed"), invalid));
            assertEquals(field, 2, list.getCount());
        }
        RemoteIMMessage foreign = card("foreign", "", "completed");
        foreign.setToolCard("other-scope", foreign.toolCardJson());
        ChatMessageList list = list(); update(list, Arrays.asList(card("a", "", "completed"), foreign));
        assertEquals(2, list.getCount());
    }
    @Test public void explicitTasksCannotBridgeAcrossAnOlderCardWithoutTask() throws Exception {
        ChatMessageList list = list(); update(list, Arrays.asList(card("a", "A", "completed"),
            card("older", "", "completed"), card("b", "B", "completed"), card("b2", "B", "completed")));
        assertEquals(2, list.getCount());
        TextView first = text(list, "Shell 执行 2 次"); assertNotNull(first);
        first.performClick(); layout(list); assertEquals(4, list.getCount());
    }
    @Test public void expansionSurvivesStatusUpdateAndPrependedMembers() throws Exception {
        ChatMessageList list = list();
        update(list, Arrays.asList(card("b", "", "running"), card("c", "", "running")));
        TextView summary = text(list, "Shell 执行 2 次"); assertNotNull(summary); summary.performClick(); layout(list);
        long originalId = list.getItemIdAtPosition(1);
        update(list, Arrays.asList(card("a", "", "completed"), card("b", "", "completed"), card("c", "", "completed")));
        assertEquals(4, list.getCount()); assertEquals(originalId, list.getItemIdAtPosition(2));
        assertNotNull(text(list, "运行命令 c"));
        text(list, "Shell 执行 3 次").performClick(); layout(list); assertEquals(1, list.getCount());
        update(list, Arrays.asList(card("before", "", "completed"), card("a", "", "completed"),
            card("b", "", "completed"), card("c", "", "completed")));
        assertEquals(1, list.getCount());
    }
    @Test public void quoteNavigationExpandsHiddenMemberAndKeepsActivityLast() throws Exception {
        ChatMessageList list = list(); update(list, Arrays.asList(card("a", "", "completed"), card("b", "", "completed")));
        list.showMessage("b"); layout(list); assertEquals(3, list.getCount());
        assertNotNull(text(list, "运行命令 b"));
        RemoteIMActivitySignal activity = new RemoteIMActivitySignal("owned-activity", 1,
            RemoteIMActivitySignal.Kind.MACHINE_TOOL, true, 12000);
        list.update(Arrays.asList(card("a", "", "completed"), card("b", "", "completed")), activity, 0, SCOPE, "owner", "peer");
        layout(list); assertEquals(4, list.getCount()); assertSame(activity, list.getItemAtPosition(3));
        long activityId = list.getItemIdAtPosition(3);
        text(list, "Shell 执行 2 次").performClick(); layout(list);
        assertEquals(2, list.getCount()); assertSame(activity, list.getItemAtPosition(1));
        assertEquals(activityId, list.getItemIdAtPosition(1));
    }
    @Test public void directionSenderAndAccountChangesDoNotShareDisclosure() throws Exception {
        RemoteIMMessage outgoing = new RemoteIMMessage("out", "remote-out", "owner", "peer", "运行命令 out",
            RemoteIMMessage.Direction.OUTGOING, RemoteIMMessage.Status.SENT, 100,
            null, null, null, null, RemoteIMOrigin.MACHINE);
        JSONObject json = new JSONObject(card("out", "", "completed").toolCardJson());
        outgoing.setToolCard(SCOPE, json.toString());
        ChatMessageList list = list(); update(list, Arrays.asList(card("a", "", "completed"), outgoing));
        assertEquals(2, list.getCount());
        List<RemoteIMMessage> pair = Arrays.asList(card("a", "", "completed"), card("b", "", "completed"));
        update(list, pair); text(list, "Shell 执行 2 次").performClick(); layout(list); assertEquals(3, list.getCount());
        list.update(pair, null, 0, "other-scope", "owner", "peer"); layout(list);
        assertEquals(2, list.getCount());
        update(list, pair); assertEquals(1, list.getCount());
    }
    @Test public void parsedCommandsKeepFullLiteralInputAndBoundOutputUntilDisclosed() throws Exception {
        RemoteIMMessage value = card("detail", "", "completed");
        JSONObject json = new JSONObject(value.toolCardJson());
        String command = "printf '<tag> & hello\\n'\necho second";
        String output = "x".repeat(8191) + "🙂" + "last";
        json.getJSONObject("item").put("command", command).put("durationMs", 1234).put("exitCode", 0);
        json.put("output", output).put("incomplete", true); value.setToolCard(SCOPE, json.toString());
        RemoteIMToolCard card = RemoteIMToolCard.read(value, SCOPE, "owner", "peer");
        assertNotNull(card); assertEquals("已完成 Shell", card.title);
        assertEquals(command, card.input); assertEquals("/owned", card.workingDirectory);
        assertEquals(output, card.output);
        RemoteIMToolCardView.State state = new RemoteIMToolCardView.State();
        RemoteIMToolCardView view = new RemoteIMToolCardView(ApplicationProvider.getApplicationContext(), card, state);
        assertEquals(View.GONE, view.getChildAt(1).getVisibility());
        assertNull(text(view, "last"));
        view.getChildAt(0).performClick(); assertTrue(state.expanded);
        assertNotNull(text(view, command)); assertNotNull(text(view, "部分详情不可用"));
        assertNull(text(view, "last"));
        TextView more = text(view, "显示更多"); assertNotNull(more); more.performClick();
        assertNotNull(text(view, "last"));
        RemoteIMToolCardView rebound = new RemoteIMToolCardView(ApplicationProvider.getApplicationContext(), card, state);
        assertEquals(View.VISIBLE, rebound.getChildAt(1).getVisibility()); assertNotNull(text(rebound, "last"));
    }
    @Test public void longShellDetailsStayNextToTheSummaryOnResize() throws Exception {
        ChatMessageList list = listWithOriginalActions(new AtomicReference<>());
        List<RemoteIMMessage> values = new ArrayList<>();
        for (int i = 0; i < 12; i++) values.add(card("shell" + i, "", "completed"));
        RemoteIMMessage first = values.get(0);
        JSONObject payload = new JSONObject(first.toolCardJson());
        String command = "echo owned long command with several words and spaces\n".repeat(22);
        payload.getJSONObject("item").put("command", command);
        first.setToolCard(SCOPE, payload.toString());
        update(list, values);
        assertTrue(text(list, "Shell 执行 12 次").performClick());
        layout(list);
        assertEquals(13, list.getCount());
        RemoteIMToolCardView card = list.getChildAt(1).findViewWithTag(MessageToolCardView.TAG);
        assertTrue(card.getChildAt(0).performClick());
        for (int width : new int[] {400, 320, 760}) {
            list.setSelectionFromTop(0, 0);
            layout(list, width);
            TextView summary = text(list, "Shell 执行 12 次");
            assertNotNull(summary);
            card = list.getChildAt(1).findViewWithTag(MessageToolCardView.TAG);
            assertNotNull(text(card, "echo owned long command"));
            int[] top = new int[2], detail = new int[2];
            summary.getLocationInWindow(top);
            card.getChildAt(0).getLocationInWindow(detail);
            int gap = detail[1] - top[1] - summary.getHeight();
            assertTrue("Unexpected tool gap " + gap, gap >= 0 && gap <= MaiChatTheme.dp(list.getContext(), 24));
        }
    }
    @Test public void anExpandedHeaderKeepsItsViewportOffsetAcrossUpdatesAndEarlierMembers() throws Exception {
        ChatMessageList list = list(); List<RemoteIMMessage> values = new ArrayList<>();
        for (int i = 0; i < 20; i++) values.add(message("before" + i, "before " + i));
        for (int i = 0; i < 12; i++) values.add(card("call" + i, "", "running"));
        for (int i = 0; i < 20; i++) values.add(message("after" + i, "after " + i));
        update(list, values); list.setSelectionFromTop(20, -9); layout(list);
        TextView summary = text(list, "Shell 执行 12 次"); assertNotNull(summary); summary.performClick(); layout(list);
        list.setSelectionFromTop(20, -9); layout(list);
        assertEquals(20, list.getFirstVisiblePosition()); int offset = list.firstVisibleOffset();
        for (int i = 0; i < 12; i++) values.set(20 + i, card("call" + i, "", "completed"));
        update(list, values);
        assertEquals("The visible summary must remain the visible anchor", 20, list.getFirstVisiblePosition());
        assertEquals(offset, list.firstVisibleOffset());
        values.add(20, card("earlier-call", "", "completed")); update(list, values);
        assertEquals(20, list.getFirstVisiblePosition()); assertEquals(offset, list.firstVisibleOffset());
        assertNotNull(text(list, "Shell 执行 13 次"));
    }
    @Test public void changedToolTextRefreshesOriginalActionsWhileKeepingDetailDisclosure() throws Exception {
        AtomicReference<String> actionText = new AtomicReference<>();
        ChatMessageList list = listWithOriginalActions(actionText);
        RemoteIMMessage started = message("changing", "初始命令摘要");
        started.setToolCard(SCOPE, card("changing", "", "running").toolCardJson());
        update(list, Arrays.asList(started));
        TextView summary = text(list, "Shell 执行 1 次"); assertNotNull(summary);
        assertTrue(summary.performClick()); layout(list);
        RemoteIMToolCardView initial = list.getChildAt(1).findViewWithTag(RemoteIMToolCardView.TAG);
        assertNotNull(initial); initial.getChildAt(0).performClick(); layout(list);
        assertEquals(View.VISIBLE, initial.getChildAt(1).getVisibility());
        RemoteIMMessage completed = message("changing", "完成时更新的命令摘要");
        completed.setToolCard(SCOPE, card("changing", "", "completed").toolCardJson());
        update(list, Arrays.asList(completed));
        assertTrue(list.getChildAt(1).performLongClick());
        assertEquals("The displayed message and its original actions must use the same snapshot",
            completed.text(), actionText.get());
        RemoteIMToolCardView current = list.getChildAt(1).findViewWithTag(RemoteIMToolCardView.TAG);
        assertNotNull(current); assertEquals(View.VISIBLE, current.getChildAt(1).getVisibility());
    }
    @Test public void outputOnlyUpdatesRetainTheMountedCardAndItsOriginalActions() throws Exception {
        AtomicReference<String> actionText = new AtomicReference<>();
        ChatMessageList list = listWithOriginalActions(actionText);
        RemoteIMMessage initial = card("output-update", "", "running");
        update(list, Arrays.asList(initial));
        TextView summary = text(list, "Shell 执行 1 次"); assertNotNull(summary);
        assertTrue(summary.performClick()); layout(list);
        View originalShell = list.getChildAt(1);
        RemoteIMToolCardView originalCard = originalShell.findViewWithTag(RemoteIMToolCardView.TAG);
        assertNotNull(originalCard); originalCard.getChildAt(0).performClick(); layout(list);
        RemoteIMMessage updated = initial.snapshot();
        updated.setToolCard(SCOPE, new JSONObject(initial.toolCardJson()).put("output", "latest owned output").toString());
        update(list, Arrays.asList(updated));
        assertSame(originalShell, list.getChildAt(1));
        assertSame(originalCard, list.getChildAt(1).findViewWithTag(RemoteIMToolCardView.TAG));
        assertNotNull(text(originalCard, "latest owned output"));
        assertTrue(list.getChildAt(1).performLongClick()); assertEquals(updated.text(), actionText.get());
    }
}
