// 文件作用：验证普通 IM 工具详情独立披露参数、工作目录和输出，并保留原文、审计信息及按需分页。
package com.kongshang.maichat;

import static org.junit.Assert.*;

import android.text.Selection;
import android.text.Spannable;
import android.view.View;
import android.view.ViewGroup;
import android.widget.LinearLayout;
import android.widget.TextView;
import androidx.test.core.app.ApplicationProvider;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import org.json.JSONObject;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34, qualifiers = "w400dp-h800dp-mdpi")
public final class RemoteIMToolFieldsTest {
    private static final String SCOPE = "[\"123\",\"owner\"]";
    private static final String COMMAND = " python - <<'PY'\nprint('<owned-input> & literal \\n')\nPY\t ";
    private static final String CWD = " /owned/工作目录/space & <directory> 🙂\t ";
    private static final String OUTPUT = "\t<owned-output> & result 🙂\n ";
    private static final String ERROR = " \n<owned-error> & exact\t ";

    @Test public void durationAloneNeverSuppliesCommandInput() throws Exception {
        RemoteIMToolCard card = read(message(new JSONObject().put("durationMs", 53), ""));
        assertEquals("", card.input);
        assertEquals("53 毫秒", card.metadata);
        assertEquals("Shell", card.tool);
    }

    @Test public void commandDirectoryAndOutputUseSeparateLabeledSections() throws Exception {
        RemoteIMMessage message = message(new JSONObject().put("command", COMMAND).put("cwd", CWD), OUTPUT);
        String originalJson = message.toolCardJson(), originalText = message.text();
        RemoteIMToolCard card = read(message);
        assertBytes(COMMAND, card.input);
        assertBytes(OUTPUT, card.output);
        RemoteIMToolCardView view = view(card, new RemoteIMToolCardView.State());
        assertEquals(View.GONE, view.getChildAt(1).getVisibility());
        view.getChildAt(0).performClick();
        assertEquals(Arrays.asList("参数", "工作目录", "输出"), visibleHeadings(view));
        assertSection(view, "参数", COMMAND);
        assertSection(view, "工作目录", CWD);
        assertSection(view, "输出", OUTPUT);
        assertFalse(value(section(view, "参数")).getText().toString().contains(CWD));
        assertBytes(originalJson, card.json);
        assertBytes(originalJson, message.toolCardJson());
        assertBytes(originalText, message.text());
        assertBytes(originalJson, message.snapshot().toolCardJson());
    }

    @Test public void argumentTextAndObjectsKeepTheirExistingRepresentationBesideDirectory() throws Exception {
        String arguments = " \n{ \"literal\": \"<tag> & \\n\", \"spaces\":  [1,  2] }\t ";
        JSONObject object = new JSONObject().put("literal", " <tag> & text\n ").put("count", 2);
        for (Object raw : new Object[] {arguments, object}) {
            RemoteIMMessage message = message(new JSONObject().put("arguments", raw).put("cwd", CWD), OUTPUT);
            RemoteIMToolCard card = read(message);
            String expected = raw instanceof String ? (String) raw : object.toString(2);
            assertBytes(expected, card.input);
            RemoteIMToolCardView view = view(card, new RemoteIMToolCardView.State());
            view.getChildAt(0).performClick();
            assertEquals(Arrays.asList("参数", "工作目录", "输出"), visibleHeadings(view));
            assertSection(view, "参数", expected);
            assertSection(view, "工作目录", CWD);
            assertBytes(message.toolCardJson(), card.json);
        }
    }

    @Test public void absentEmptyNullOrNonStringDirectoryNeverCreatesAVisibleSection() throws Exception {
        for (Object directory : new Object[] {null, "", JSONObject.NULL, 42, new JSONObject().put("path", "/invented")}) {
            JSONObject item = new JSONObject().put("command", COMMAND);
            if (directory != null) item.put("cwd", directory);
            RemoteIMToolCard card = read(message(item, OUTPUT));
            assertBytes(COMMAND, card.input);
            RemoteIMToolCardView view = view(card, new RemoteIMToolCardView.State());
            view.getChildAt(0).performClick();
            assertEquals(Arrays.asList("参数", "输出"), visibleHeadings(view));
            LinearLayout directorySection = section(view, "工作目录");
            assertTrue(directorySection == null || directorySection.getVisibility() == View.GONE);
            assertSection(view, "参数", COMMAND);
            assertSection(view, "输出", OUTPUT);
        }
    }

    @Test public void directoryAndOutputAreLazyAndHaveIndependentUnicodeSafePages() throws Exception {
        String directory = "d".repeat(8191) + "🙂" + "directory-end";
        String output = "o".repeat(8191) + "🙂" + "output-end";
        RemoteIMToolCard card = read(message(new JSONObject().put("command", COMMAND).put("cwd", directory), output));
        RemoteIMToolCardView.State state = new RemoteIMToolCardView.State();
        RemoteIMToolCardView view = view(card, state);
        LinearLayout directorySection = section(view, "工作目录");
        assertNotNull("A real cwd must have its own lazy detail block", directorySection);
        assertEquals("", value(directorySection).getText().toString());
        assertEquals("", value(section(view, "参数")).getText().toString());
        assertEquals("", value(section(view, "输出")).getText().toString());
        view.getChildAt(0).performClick();
        assertSection(view, "参数", COMMAND);
        assertEquals("d".repeat(8191), value(directorySection).getText().toString());
        assertEquals("o".repeat(8191), value(section(view, "输出")).getText().toString());
        TextView directoryMore = more(directorySection);
        assertEquals(View.VISIBLE, directoryMore.getVisibility());
        assertTrue(directoryMore.performClick());
        assertSection(view, "工作目录", directory);
        assertEquals(View.GONE, directoryMore.getVisibility());
        assertEquals("o".repeat(8191), value(section(view, "输出")).getText().toString());
        assertEquals(View.VISIBLE, more(section(view, "输出")).getVisibility());
        view.getChildAt(0).performClick();
        RemoteIMToolCardView rebound = view(card, state);
        assertEquals(View.GONE, rebound.getChildAt(1).getVisibility());
        assertEquals("", value(section(rebound, "工作目录")).getText().toString());
        rebound.getChildAt(0).performClick();
        assertSection(rebound, "工作目录", directory);
        assertEquals("o".repeat(8191), value(section(rebound, "输出")).getText().toString());
        assertBytes(output, card.output);
    }

    @Test public void mountedUpdatesRetainIndependentSelectionsAndAuditFields() throws Exception {
        JSONObject item = new JSONObject().put("command", COMMAND).put("cwd", CWD)
            .put("error", ERROR).put("durationMs", 1234).put("exitCode", 2);
        RemoteIMMessage message = message(item, OUTPUT);
        message.setToolCard(SCOPE, new JSONObject(message.toolCardJson()).put("outputTruncated", true).toString());
        RemoteIMToolCard card = read(message);
        RemoteIMToolCardView.State state = new RemoteIMToolCardView.State();
        RemoteIMToolCardView view = view(card, state);
        view.getChildAt(0).performClick();
        LinearLayout directorySection = section(view, "工作目录");
        assertNotNull(directorySection);
        TextView input = value(section(view, "参数")), directory = value(directorySection);
        Selection.setSelection((Spannable) input.getText(), 1, 8);
        Selection.setSelection((Spannable) directory.getText(), 2, 9);
        RemoteIMMessage updated = message.snapshot();
        updated.setToolCard(SCOPE, new JSONObject(message.toolCardJson()).put("output", "latest output\n").toString());
        view.setCard(read(updated));
        assertTrue(state.expanded);
        assertSame(input, value(section(view, "参数")));
        assertSame(directory, value(section(view, "工作目录")));
        assertEquals(1, input.getSelectionStart()); assertEquals(8, input.getSelectionEnd());
        assertEquals(2, directory.getSelectionStart()); assertEquals(9, directory.getSelectionEnd());
        assertSection(view, "参数", COMMAND);
        assertSection(view, "工作目录", CWD);
        assertSection(view, "输出", "latest output\n");
        assertSection(view, "错误", ERROR);
        assertNotNull(exactText(view, "1.23 秒 · 退出码 2"));
        assertNotNull(exactText(view, "部分详情不可用或输出已截断。"));
        JSONObject noDirectory = new JSONObject(updated.toolCardJson());
        noDirectory.getJSONObject("item").remove("cwd");
        updated.setToolCard(SCOPE, noDirectory.toString());
        view.setCard(read(updated));
        assertEquals(View.GONE, directorySection.getVisibility());
        assertEquals(Arrays.asList("参数", "输出", "错误"), visibleHeadings(view));
        assertSection(view, "参数", COMMAND);
        assertSection(view, "错误", ERROR);
    }

    @Test public void everyTruncationFlagKeepsTheExistingAuditWarning() throws Exception {
        for (String flag : new String[] {"incomplete", "truncated", "outputTruncated"}) {
            RemoteIMMessage message = message(new JSONObject().put("command", COMMAND).put("cwd", CWD)
                .put("error", ERROR).put("durationMs", 1234).put("exitCode", 2), OUTPUT);
            message.setToolCard(SCOPE, new JSONObject(message.toolCardJson()).put(flag, true).toString());
            RemoteIMToolCard card = read(message);
            assertEquals("1.23 秒 · 退出码 2", card.metadata);
            assertEquals("error", card.phase);
            assertEquals("失败 Shell", card.title);
            assertBytes(ERROR, card.error);
            RemoteIMToolCardView view = view(card, new RemoteIMToolCardView.State());
            view.getChildAt(0).performClick();
            assertNotNull(exactText(view, "部分详情不可用或输出已截断。"));
            assertSection(view, "错误", ERROR);
            assertBytes(message.toolCardJson(), card.json);
        }
    }

    private static RemoteIMMessage message(JSONObject item, String output) throws Exception {
        RemoteIMMessage message = ChatToolMessageListTest.message("fields", "原始消息\n" + COMMAND + OUTPUT + "原文结束");
        JSONObject json = new JSONObject().put("schema", "multi-ai-code-tool-card").put("version", 1)
            .put("cardKey", "fields").put("scopeKey", SCOPE).put("peerId", "peer")
            .put("sourceSessionId", "source").put("threadId", "thread").put("turnId", "turn")
            .put("itemId", "fields").put("toolType", "commandExecution").put("phase", "completed")
            .put("title", COMMAND).put("output", output).put("item", item);
        message.setToolCard(SCOPE, json.toString());
        return message;
    }
    private static RemoteIMToolCard read(RemoteIMMessage message) {
        RemoteIMToolCard card = RemoteIMToolCard.read(message, SCOPE, "owner", "peer");
        assertNotNull(card);
        return card;
    }
    private static RemoteIMToolCardView view(RemoteIMToolCard card, RemoteIMToolCardView.State state) {
        return new RemoteIMToolCardView(ApplicationProvider.getApplicationContext(), card, state);
    }
    private static LinearLayout section(RemoteIMToolCardView view, String heading) {
        LinearLayout details = (LinearLayout) view.getChildAt(1);
        for (int i = 0; i < details.getChildCount(); i++) {
            View child = details.getChildAt(i);
            if (!(child instanceof LinearLayout)) continue;
            LinearLayout block = (LinearLayout) child;
            if (block.getChildCount() > 0 && block.getChildAt(0) instanceof TextView
                && heading.contentEquals(((TextView) block.getChildAt(0)).getText())) return block;
        }
        return null;
    }
    private static TextView value(LinearLayout section) { return (TextView) section.getChildAt(1); }
    private static TextView more(LinearLayout section) {
        // The shared field renderer now inserts read status before page actions.
        // Locate the actual canonical-card action, never a fixed child slot.
        for (int index = 0; index < section.getChildCount(); index++) {
            View child = section.getChildAt(index);
            if (child instanceof TextView && "显示更多".contentEquals(((TextView) child).getText()))
                return (TextView) child;
        }
        throw new AssertionError("Missing canonical field paging action");
    }
    private static List<String> visibleHeadings(RemoteIMToolCardView view) {
        List<String> headings = new ArrayList<>();
        LinearLayout details = (LinearLayout) view.getChildAt(1);
        for (int i = 0; i < details.getChildCount(); i++) {
            View child = details.getChildAt(i);
            if (child instanceof LinearLayout && child.getVisibility() == View.VISIBLE)
                headings.add(((TextView) ((LinearLayout) child).getChildAt(0)).getText().toString());
        }
        return headings;
    }
    private static void assertSection(RemoteIMToolCardView view, String heading, String expected) {
        LinearLayout block = section(view, heading);
        assertNotNull("Missing detail section: " + heading, block);
        assertEquals(View.VISIBLE, block.getVisibility());
        assertBytes(expected, value(block).getText().toString());
        assertTrue(value(block).isTextSelectable());
    }
    private static void assertBytes(String expected, String actual) {
        assertArrayEquals(expected.getBytes(StandardCharsets.UTF_8), actual.getBytes(StandardCharsets.UTF_8));
    }
    private static TextView exactText(View root, String text) {
        if (root.getVisibility() != View.VISIBLE) return null;
        if (root instanceof TextView && text.contentEquals(((TextView) root).getText())) return (TextView) root;
        if (root instanceof ViewGroup) for (int i = 0; i < ((ViewGroup) root).getChildCount(); i++) {
            TextView found = exactText(((ViewGroup) root).getChildAt(i), text);
            if (found != null) return found;
        }
        return null;
    }
}
