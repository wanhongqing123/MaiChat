// Owned fake task receipts exercise the native dialog without an Agent or network.
package com.kongshang.maichat;

import static org.junit.Assert.*;

import android.app.Activity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.EditText;
import android.widget.TextView;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.function.Consumer;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34, manifest = Config.NONE)
public final class AIAssistantTaskDialogTest {
    private final List<JSONObject> requests = new ArrayList<>();
    private final List<Consumer<JSONObject>> callbacks = new ArrayList<>();
    private AIAssistantTaskDialog dialog;

    @Test @org.robolectric.annotation.GraphicsMode(org.robolectric.annotation.GraphicsMode.Mode.NATIVE)
    @Config(sdk = 34, qualifiers = "mdpi")
    public void unavailableTaskListPresentation() throws Exception {
        open();
        reply(0, new JSONObject().put("ok", false).put("error", "本机会话尚未准备好，请重新打开创作中心"));
        MobilePageReturnTest.capture(dialog.window().getWindow().getDecorView(), "tasks", 430, 820);
        dialog.window().dismiss();
    }

    private void open() {
        Activity activity = Robolectric.buildActivity(Activity.class).setup().get();
        dialog = new AIAssistantTaskDialog(activity, "测试会话", "session-a", (request, callback) -> {
            requests.add(request); callbacks.add(callback);
        });
        assertTrue("Construction must not fetch", requests.isEmpty());
        dialog.show();
    }
    private void reply(int index, JSONObject response) throws Exception {
        response.put("requestId", requests.get(index).getString("requestId"));
        response.put("session_id", "session-a");
        callbacks.get(index).accept(response);
    }
    private JSONObject task() throws Exception {
        return new JSONObject().put("task_id", "task-a").put("title", "每次检查")
            .put("status", "scheduled").put("revision", 7)
            .put("execute_at_utc_ms", System.currentTimeMillis() + 3600000)
            .put("repeat_interval_seconds", 90);
    }
    private void list() throws Exception {
        reply(0, new JSONObject().put("ok", true).put("tasks", new JSONArray().put(task()))
            .put("has_more", false).put("next_offset", 1));
    }
    @Test public void explicitOpeningListsAndDismissIgnoresLateReceipt() throws Exception {
        open();
        assertEquals("session_task_list", requests.get(0).getString("action"));
        dialog.dismiss();
        reply(0, new JSONObject().put("ok", true).put("tasks", new JSONArray().put(task())));
        assertFalse(dialog.window().isShowing());
        assertEquals(1, requests.size());
    }
    @Test public void executionHelpDisclosesFullLimitsWithoutRequestOrLosingEditorDraft() throws Exception {
        open(); list(); click("新建任务");
        EditText draft = (EditText) tagged(dialog.window().getWindow().getDecorView(), "task_instruction");
        draft.setText("保留我的草稿");
        String limits = "执行沿用该会话的模型与审批策略，可能消耗模型额度。所属设备的 MaiChat 须保持运行、唤醒和联网；手机挂起、强制退出或关闭 App 后不保证执行。\n最多显示 200 条任务；这里只显示最近结果。运行中的任务请在聊天中使用停止控制。\n间隔为 60 秒至 366 天。执行结束后跳过已错过的时点，不重叠或补跑积压。";
        View details = find(limits);
        assertEquals(View.GONE, details.getVisibility());
        assertTrue(tagged(dialog.window().getWindow().getDecorView(), "任务说明").performClick());
        assertEquals(View.VISIBLE, details.getVisibility());
        assertTrue(tagged(dialog.window().getWindow().getDecorView(), "任务说明").performClick());
        assertEquals(View.GONE, details.getVisibility());
        assertEquals("保留我的草稿", draft.getText().toString());
        assertEquals("Help is presentation only", 1, requests.size());
        assertNotNull(find("需设备运行、唤醒且在线 · 可能消耗额度"));
    }
    @Test public void emptySheetAndBackDoNotCreateATask() throws Exception {
        open();
        reply(0, new JSONObject().put("ok", true).put("tasks", new JSONArray()));
        assertNotNull(find("这个会话还没有定时任务"));
        click("新建任务");
        assertNotNull(find("新建定时任务"));
        assertNotNull(find("创建"));
        assertFalse(tagged(dialog.window().getWindow().getDecorView(), "task_interval").isShown());
        android.widget.Switch toggle = (android.widget.Switch) find("按固定间隔重复");
        assertTrue(toggle.isEnabled());
        toggle.performClick();
        assertTrue(toggle.isChecked());
        assertTrue(tagged(dialog.window().getWindow().getDecorView(), "task_interval").isShown());
        click("返回");
        assertNotNull(find("这个会话还没有定时任务"));
        assertEquals(1, requests.size());
    }
    @Test public void intervalValidationPreservesSecondsAndBounds() {
        assertEquals(0, AIAssistantTaskDialog.intervalSeconds(false, "", 0));
        assertEquals(90, AIAssistantTaskDialog.intervalSeconds(true, "90", 0));
        assertEquals(120, AIAssistantTaskDialog.intervalSeconds(true, "2", 1));
        assertEquals(31622400, AIAssistantTaskDialog.intervalSeconds(true, "366", 3));
        for (String invalid : new String[]{"59", "-60", "1.5", "9223372036854775807"}) {
            try { AIAssistantTaskDialog.intervalSeconds(true, invalid, 0); fail(invalid); }
            catch (IllegalArgumentException expected) { }
        }
    }
    @Test public void editorAcceptsKeyboardAfterOpeningTheNonInputTaskList() throws Exception {
        open(); list(); click("新建任务");
        int flags = dialog.window().getWindow().getAttributes().flags;
        assertEquals("The initial list must not block the later editor IME", 0,
            flags & android.view.WindowManager.LayoutParams.FLAG_ALT_FOCUSABLE_IM);
        View input = tagged(dialog.window().getWindow().getDecorView(), "task_instruction");
        assertTrue(input.isEnabled());
        assertTrue(input.requestFocus());
    }
    @Test public void editingWaitsForAllOriginalUtf8BytesAndPreservesExactInterval() throws Exception {
        open(); list(); assertTrue(tagged(dialog.window().getWindow().getDecorView(), "task_row_task-a").performClick());
        byte[] bytes = "任务内容".getBytes(StandardCharsets.UTF_8);
        assertFalse(find("保存").isEnabled());
        reply(1, page(bytes, 0, 2, false));
        assertEquals(7, requests.get(2).getLong("expected_revision"));
        assertEquals(2, requests.get(2).getInt("instruction_offset_bytes"));
        assertFalse(find("保存").isEnabled());
        reply(2, page(bytes, 2, bytes.length, true));
        assertEquals("任务内容", ((EditText) tagged(dialog.window().getWindow().getDecorView(), "task_instruction")).getText().toString());
        assertEquals("90", ((EditText) tagged(dialog.window().getWindow().getDecorView(), "task_interval")).getText().toString());
        ((EditText) tagged(dialog.window().getWindow().getDecorView(), "task_title")).setText("修改标题");
        click("保存");
        assertFalse(requests.get(3).has("repeat_interval_seconds"));
        assertFalse(requests.get(3).has("instruction"));
        assertFalse(requests.get(3).has("execute_at_utc_ms"));
        assertEquals(7, requests.get(3).getLong("expected_revision"));
    }
    private JSONObject page(byte[] bytes, int from, int end, boolean complete) throws Exception {
        return new JSONObject().put("ok", true).put("task", task())
            .put("instruction_base64", android.util.Base64.encodeToString(java.util.Arrays.copyOfRange(bytes, from, end), android.util.Base64.NO_WRAP))
            .put("instruction_total_bytes", bytes.length).put("next_offset_bytes", complete ? 0 : end).put("complete", complete);
    }
    @Test public void failedSaveRetainsDraftAndIdenticalRetryIdButEditingCreatesNewId() throws Exception {
        open(); list(); click("新建任务");
        EditText title = (EditText) tagged(dialog.window().getWindow().getDecorView(), "task_title");
        EditText instruction = (EditText) tagged(dialog.window().getWindow().getDecorView(), "task_instruction");
        title.setText("草稿"); instruction.setText("保留内容"); click("创建");
        String first = requests.get(1).getString("requestId");
        reply(1, new JSONObject().put("ok", false).put("errorCode", "timeout").put("error", "等待超时"));
        assertEquals("保留内容", instruction.getText().toString());
        instruction.setText("暂时修改"); instruction.setText("保留内容");
        click("创建"); assertEquals(first, requests.get(2).getString("requestId"));
        reply(2, new JSONObject().put("ok", false).put("error", "仍未确认"));
        instruction.setText("修改内容"); click("创建");
        assertNotEquals(first, requests.get(3).getString("requestId"));
    }
    @Test public void titleOnlyUpdatePreservesOriginalCrlfAndUnchangedOverdueTime() throws Exception {
        open(); list(); assertTrue(tagged(dialog.window().getWindow().getDecorView(), "task_row_task-a").performClick());
        byte[] bytes = "第一行\r\n第二行\r\n".getBytes(StandardCharsets.UTF_8);
        JSONObject overdue = page(bytes, 0, bytes.length, true);
        overdue.getJSONObject("task").put("execute_at_utc_ms", System.currentTimeMillis() - 3600000);
        reply(1, overdue);
        ((EditText) tagged(dialog.window().getWindow().getDecorView(), "task_title")).setText("只改标题");
        click("保存");
        assertEquals("session_task_update", requests.get(2).getString("action"));
        assertEquals("只改标题", requests.get(2).getString("title"));
        assertFalse(requests.get(2).has("instruction"));
        assertFalse(requests.get(2).has("execute_at_utc_ms"));
        assertFalse(requests.get(2).has("repeat_interval_seconds"));
        assertEquals(5, requests.get(2).length());
    }
    @Test public void unchangedEditorReturnsToListWithoutMutation() throws Exception {
        open(); list(); assertTrue(tagged(dialog.window().getWindow().getDecorView(), "task_row_task-a").performClick());
        byte[] bytes = "原始内容".getBytes(StandardCharsets.UTF_8);
        reply(1, page(bytes, 0, bytes.length, true));
        click("保存");
        assertEquals("session_task_list", requests.get(2).getString("action"));
        assertEquals(3, requests.size());
    }
    @Test public void revisionChangeBetweenPagesKeepsEditorAndSaveDisabled() throws Exception {
        open(); list(); assertTrue(tagged(dialog.window().getWindow().getDecorView(), "task_row_task-a").performClick());
        byte[] bytes = "hello".getBytes(StandardCharsets.UTF_8);
        reply(1, page(bytes, 0, 2, false));
        JSONObject changed = page(bytes, 2, 5, true);
        changed.getJSONObject("task").put("revision", 8);
        reply(2, changed);
        assertFalse(find("保存").isEnabled());
        assertEquals("", ((EditText) tagged(dialog.window().getWindow().getDecorView(), "task_instruction")).getText().toString());
    }
    private void click(String text) { assertTrue(find(text).performClick()); }
    private View find(String text) {
        View result = text(dialog.window().getWindow().getDecorView(), text);
        assertNotNull(text, result); return result;
    }
    private static View text(View view, String value) {
        if (view instanceof TextView && value.contentEquals(((TextView) view).getText())) return view;
        if (view instanceof ViewGroup) for (int i = 0; i < ((ViewGroup) view).getChildCount(); i++) {
            View result = text(((ViewGroup) view).getChildAt(i), value); if (result != null) return result;
        }
        return null;
    }
    private static View tagged(View view, String tag) {
        if (tag.equals(view.getTag())) return view;
        if (view instanceof ViewGroup) for (int i = 0; i < ((ViewGroup) view).getChildCount(); i++) {
            View result = tagged(((ViewGroup) view).getChildAt(i), tag); if (result != null) return result;
        }
        return null;
    }
}
