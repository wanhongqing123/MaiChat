// 文件作用：验证普通 IM 工具标题只显示状态和工具名，完整命令仅在展开详情中出现一次。
package com.kongshang.maichat;

import static org.junit.Assert.*;

import android.app.Activity;
import android.content.Context;
import android.text.Selection;
import android.text.Spannable;
import android.text.TextUtils;
import android.view.View;
import android.view.ViewGroup;
import android.widget.LinearLayout;
import android.widget.TextView;
import androidx.test.core.app.ApplicationProvider;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.After;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;
import org.robolectric.util.ReflectionHelpers;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34, qualifiers = "w400dp-h800dp-mdpi")
public final class RemoteIMToolTitleTest {
    private static final String SCOPE = "[\"123\",\"owner\"]";
    private static final String INPUT_MARKER = "owned_python_input_marker";
    private static final String COMMAND = "python - <<'PY'\nfrom pathlib import Path\n"
        + "text = '\u003ctag\u003e & literal \\n'\n"
        + "# " + "preserve whitespace and script details; ".repeat(20) + "\n"
        + "print('" + INPUT_MARKER + "')\nprint(text)\nPY";
    private static final String CWD = "/owned/project with spaces";
    private static final String OUTPUT = " first line\n<tag> & output 🙂\tlast line \n";
    private static final String ORIGINAL_TEXT = "远端原始消息\n" + COMMAND + "\n" + OUTPUT + "原文结束";
    private Activity mountedSurface;

    @After public void closeMountedSurface() { if (mountedSurface != null) mountedSurface.finish(); }

    @Test public void longPythonCommandAppearsOnceOnlyAfterDisclosure() throws Exception {
        RemoteIMMessage message = command("call", "completed", OUTPUT);
        String originalJson = message.toolCardJson();
        RemoteIMToolCard card = read(message);
        assertEquals("已完成 Shell", card.title);
        assertBytes(COMMAND, card.input);
        assertBytes(CWD, card.workingDirectory);
        assertBytes(OUTPUT, card.output);
        assertBytes(originalJson, card.json);
        RemoteIMToolCardView.State state = new RemoteIMToolCardView.State();
        RemoteIMToolCardView view = new RemoteIMToolCardView(context(), card, state);
        TextView title = (TextView) view.getChildAt(0);
        assertSingleLine(title);
        assertEquals("Shell", title.getText().toString());
        assertEquals(false, ((ToolCallPresentation.Indicator) title.getCompoundDrawablesRelative()[2]).expanded);
        assertFalse(title.getContentDescription().toString().contains(INPUT_MARKER));
        assertEquals(View.GONE, view.getChildAt(1).getVisibility());
        assertEquals(0, occurrences(view, INPUT_MARKER));
        assertTrue(title.performClick());
        assertTrue(state.expanded);
        assertEquals(View.VISIBLE, view.getChildAt(1).getVisibility());
        assertEquals(1, occurrences(view, INPUT_MARKER));
        TextView input = exactText(view, card.input);
        assertNotNull(input);
        assertTrue(input.isTextSelectable());
        assertNotNull(exactText(view, OUTPUT));
        assertTrue(title.performClick());
        assertFalse(state.expanded);
        assertEquals(0, occurrences(view, INPUT_MARKER));
        assertBytes(originalJson, message.toolCardJson());
        assertBytes(ORIGINAL_TEXT, message.text());
        assertBytes(originalJson, message.snapshot().toolCardJson());
    }

    @Test public void mountedLongCommandRetainsSelectionThroughStatusAndOutputUpdates() throws Exception {
        ChatMessageList list = new ChatMessageList(context(), new ChatMessageList.Renderer() {
            @Override public View messageView(RemoteIMMessage message) { return new TextView(context()); }
            @Override public View toolView(RemoteIMMessage message, RemoteIMToolCard card, RemoteIMToolCardView.State state) {
                // The production bubble owns the list binding tag; the nested
                // card keeps its own tag so output updates find the mounted view.
                LinearLayout shell = new LinearLayout(context());
                shell.addView(new RemoteIMToolCardView(context(), card, state));
                return shell;
            }
        });
        // Shared rows reject clicks outside an attached window. Use an owned
        // ordinary Activity, without MainActivity's account or SDK lifecycle.
        mountedSurface = Robolectric.buildActivity(Activity.class).setup().visible().get();
        mountedSurface.setContentView(list);
        update(list, command("call", "running", "initial output"));
        // The production group summary lives inside the shared MessageRowView's
        // ToolRun container; the wrapper is no longer the summary TextView.
        assertTrue(list.getChildAt(0) instanceof MessageRowView);
        TextView group = groupSummary(list.getChildAt(0));
        assertNotNull(group);
        assertTrue("The real shared summary must have an attached lifetime", group.isAttachedToWindow());
        assertTrue(group.getText().toString().contains("Shell 执行 1 次"));
        assertTrue(group.performClick());
        layout(list);
        assertEquals("Disclosure projects the summary and its original call", 2, list.getCount());
        View shell = ownedToolShell(list, "call");
        assertEquals("The owned renderer has exactly one nested card", 1, ((ViewGroup) shell).getChildCount());
        assertTrue(((ViewGroup) shell).getChildAt(0) instanceof RemoteIMToolCardView);
        RemoteIMToolCardView mounted = (RemoteIMToolCardView) ((ViewGroup) shell).getChildAt(0);
        assertSame(shell, mounted.getParent());
        TextView title = (TextView) mounted.getChildAt(0);
        assertEquals("Shell", title.getText().toString());
        assertEquals(false, ((ToolCallPresentation.Indicator) title.getCompoundDrawablesRelative()[2]).expanded);
        assertBadge(title, MaiChatTheme.LINK, MaiChatTheme.ACCENT_SOFT);
        assertTrue(title.performClick());
        TextView input = exactText(mounted, COMMAND);
        assertNotNull(input);
        Selection.setSelection((Spannable) input.getText(), 2, 10);
        update(list, command("call", "completed", OUTPUT));
        assertSame(shell, ownedToolShell(list, "call"));
        assertSame(mounted, ((ViewGroup) shell).getChildAt(0));
        assertSame(title, mounted.getChildAt(0));
        assertSame(input, exactText(mounted, COMMAND));
        assertEquals(2, input.getSelectionStart());
        assertEquals(10, input.getSelectionEnd());
        assertEquals(View.VISIBLE, mounted.getChildAt(1).getVisibility());
        assertEquals("Shell", title.getText().toString());
        assertEquals(true, ((ToolCallPresentation.Indicator) title.getCompoundDrawablesRelative()[2]).expanded);
        assertBadge(title, MaiChatTheme.SUCCESS, MaiChatTheme.ACCENT_SOFT);
        assertNotNull(exactText(mounted, OUTPUT));
        update(list, command("call", "failed", "failure output\n"));
        assertSame(shell, ownedToolShell(list, "call"));
        assertSame(mounted, ((ViewGroup) shell).getChildAt(0));
        assertEquals("Shell", title.getText().toString());
        assertEquals(true, ((ToolCallPresentation.Indicator) title.getCompoundDrawablesRelative()[2]).expanded);
        assertBadge(title, MaiChatTheme.DANGER, MaiChatTheme.DANGER_SOFT);
        assertEquals(2, input.getSelectionStart());
        assertEquals(10, input.getSelectionEnd());
        assertNotNull(exactText(mounted, "failure output\n"));
        assertEquals(1, occurrences(mounted, INPUT_MARKER));
    }

    @Test public void canonicalTypesWithoutCommandsUseFriendlyToolNames() throws Exception {
        String[][] names = {{"commandExecution", "Shell"}, {"fileChange", "文件修改"},
            {"webSearch", "网页搜索"}, {"imageGeneration", "图片生成"},
            {"collabAgentToolCall", "协作任务"}, {"imageView", "查看图片"}, {"sleep", "等待"}};
        for (String[] name : names) {
            JSONObject item = new JSONObject().put("arguments", "\n full argument details \t")
                .put("tool", "untrusted other tool");
            RemoteIMMessage message = fixture("call", name[0], "completed", item, OUTPUT);
            RemoteIMToolCard card = read(message);
            assertEquals(name[0], name[1], card.tool);
            assertEquals(name[0], "已完成 " + name[1], card.title);
            assertBytes("\n full argument details \t", card.input);
            assertBytes(message.toolCardJson(), card.json);
        }
    }

    @Test public void unknownTypesUseOnlyAnExplicitToolNameOrFallback() throws Exception {
        for (String tool : new String[] {"", " \t\n ", "\n Owned\t Remote  Tool \n"}) {
            JSONObject item = new JSONObject().put("tool", tool).put("arguments", COMMAND);
            RemoteIMToolCard card = read(fixture("call", "futureType", "completed", item, OUTPUT));
            String expected = tool.trim().isEmpty() ? "工具调用" : "Owned Remote Tool";
            assertEquals(expected, card.tool);
            assertEquals("已完成 " + expected, card.title);
            assertBytes(COMMAND, card.input);
        }
        RemoteIMToolCard missing = read(fixture("call", "futureType", "completed",
            new JSONObject().put("arguments", COMMAND), OUTPUT));
        assertEquals("已完成 工具调用", missing.title);
    }

    @Test public void longExplicitToolNameStaysCompleteInSingleLineTitle() throws Exception {
        String tool = "Owned " + "remote-tool-name-".repeat(30);
        RemoteIMMessage message = fixture("call", "futureType", "running",
            new JSONObject().put("tool", tool).put("arguments", COMMAND), OUTPUT);
        RemoteIMToolCard card = read(message);
        assertEquals(tool, card.tool);
        assertEquals("正在运行 " + tool, card.title);
        RemoteIMToolCardView view = new RemoteIMToolCardView(context(), card, new RemoteIMToolCardView.State());
        TextView title = (TextView) view.getChildAt(0);
        assertSingleLine(title);
        assertEquals(tool, title.getText().toString());
        assertBytes(message.toolCardJson(), card.json);
        assertBytes(COMMAND, card.input);
    }

    @Test public void compactTitlesKeepScopedGroupingAndToolCounts() throws Exception {
        RemoteIMMessage first = command("first", "completed", OUTPUT);
        RemoteIMMessage second = command("second", "completed", OUTPUT);
        RemoteIMMessage search = fixture("search", "webSearch", "completed",
            new JSONObject().put("query", "full search query"), OUTPUT);
        RemoteIMToolCard card = read(first);
        assertEquals(new JSONArray().put(SCOPE).put("peer").put("source").put("thread").put("turn").toString(), card.identity);
        assertEquals("task", card.taskId);
        ChatMessageRows rows = new ChatMessageRows();
        rows.update(Arrays.asList(first, second, search), SCOPE, "owner", "peer");
        assertEquals(1, rows.rows().size());
        ChatMessageRows.Group group = rows.rows().get(0).group;
        assertNotNull(group);
        assertEquals("内置工具调用 1 次 · Shell 执行 2 次 · 已完成", group.title);
        String groupKey = group.key;
        assertTrue(rows.toggle(groupKey));
        assertEquals(4, rows.rows().size());
        assertBytes(first.toolCardJson(), rows.rows().get(1).card.json);
        assertBytes(ORIGINAL_TEXT, rows.rows().get(1).message.text());
        rows.update(Arrays.asList(first, second, search), SCOPE, "owner", "peer");
        assertEquals(groupKey, rows.rows().get(0).group.key);
        assertTrue(rows.rows().get(0).group.expanded);
        assertNull(RemoteIMToolCard.read(first, "other-scope", "owner", "peer"));
        assertNull(RemoteIMToolCard.read(first, SCOPE, "other-owner", "peer"));
        assertNull(RemoteIMToolCard.read(first, SCOPE, "owner", "other-peer"));
    }

    private static Context context() { return ApplicationProvider.getApplicationContext(); }
    private static View ownedToolShell(ChatMessageList list, String sourceId) {
        for (int position = 0; position < list.getCount(); position++) {
            Object source = list.getItemAtPosition(position);
            if (!(source instanceof RemoteIMMessage) || !sourceId.equals(((RemoteIMMessage) source).id())) continue;
            View shell = list.getChildAt(position - list.getFirstVisiblePosition());
            assertNotNull("The exact original tool source must be mounted", shell);
            assertTrue(shell instanceof LinearLayout);
            assertSame("The retained shell belongs to this actual list", list, shell.getParent());
            return shell;
        }
        throw new AssertionError("The original owned tool source is missing: " + sourceId);
    }
    private static TextView groupSummary(View root) {
        if (root instanceof TextView && root.isClickable()
            && ((TextView) root).getText().toString().contains("Shell 执行 1 次")) return (TextView) root;
        if (root instanceof ViewGroup) for (int index = 0; index < ((ViewGroup) root).getChildCount(); index++) {
            TextView summary = groupSummary(((ViewGroup) root).getChildAt(index));
            if (summary != null) return summary;
        }
        return null;
    }
    private static RemoteIMMessage command(String id, String phase, String output) throws Exception {
        return fixture(id, "commandExecution", phase,
            new JSONObject().put("command", COMMAND).put("cwd", CWD), output);
    }
    private static RemoteIMMessage fixture(String id, String type, String phase, JSONObject item, String output) throws Exception {
        RemoteIMMessage message = ChatToolMessageListTest.message(id, ORIGINAL_TEXT);
        JSONObject json = new JSONObject().put("schema", "multi-ai-code-tool-card").put("version", 1)
            .put("cardKey", id).put("scopeKey", SCOPE).put("peerId", "peer")
            .put("sourceSessionId", "source").put("threadId", "thread").put("turnId", "turn")
            .put("taskId", "task").put("itemId", id).put("toolType", type).put("phase", phase)
            .put("title", COMMAND).put("output", output).put("item", item.put("id", id).put("type", type));
        message.setToolCard(SCOPE, json.toString());
        return message;
    }
    private static RemoteIMToolCard read(RemoteIMMessage message) {
        RemoteIMToolCard card = RemoteIMToolCard.read(message, SCOPE, "owner", "peer");
        assertNotNull(card);
        return card;
    }
    private static void update(ChatMessageList list, RemoteIMMessage message) {
        list.update(Arrays.asList(message), null, 0, SCOPE, "owner", "peer");
        layout(list);
    }
    private static void layout(ChatMessageList list) {
        list.measure(View.MeasureSpec.makeMeasureSpec(400, View.MeasureSpec.EXACTLY),
            View.MeasureSpec.makeMeasureSpec(800, View.MeasureSpec.EXACTLY));
        list.layout(0, 0, 400, 800);
    }
    private static void assertSingleLine(TextView title) {
        assertEquals(1, title.getMaxLines());
        assertEquals(TextUtils.TruncateAt.END, title.getEllipsize());
        assertEquals(MaiChatTheme.dp(title.getContext(), 44), title.getMinHeight());
    }
    private static void assertBadge(TextView title, int ink, int fill) {
        ToolCallPresentation.Indicator badge = (ToolCallPresentation.Indicator) title.getCompoundDrawablesRelative()[2];
        assertFalse(badge.status.isEmpty());
        assertEquals(ink, badge.ink);
        assertEquals(androidx.core.graphics.ColorUtils.setAlphaComponent(ink, 26), badge.fill);
    }
    private static void assertBytes(String expected, String actual) {
        assertArrayEquals(expected.getBytes(StandardCharsets.UTF_8), actual.getBytes(StandardCharsets.UTF_8));
    }
    private static int occurrences(View root, String marker) {
        if (root.getVisibility() != View.VISIBLE) return 0;
        int count = 0;
        if (root instanceof TextView) {
            String text = ((TextView) root).getText().toString();
            for (int start = 0; (start = text.indexOf(marker, start)) >= 0; start += marker.length()) count++;
        }
        if (root instanceof ViewGroup) for (int i = 0; i < ((ViewGroup) root).getChildCount(); i++)
            count += occurrences(((ViewGroup) root).getChildAt(i), marker);
        return count;
    }
    private static TextView exactText(View root, String value) {
        if (root.getVisibility() != View.VISIBLE) return null;
        if (root instanceof TextView && value.contentEquals(((TextView) root).getText())) return (TextView) root;
        if (root instanceof ViewGroup) for (int i = 0; i < ((ViewGroup) root).getChildCount(); i++) {
            TextView found = exactText(((ViewGroup) root).getChildAt(i), value);
            if (found != null) return found;
        }
        return null;
    }
}
