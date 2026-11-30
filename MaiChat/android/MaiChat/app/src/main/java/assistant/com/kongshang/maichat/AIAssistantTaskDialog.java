// Native task management uses the ordinary controller API and the clicked owner session.
// It never invokes model tools, creates wake alarms, or fetches before explicitly opened.
package com.kongshang.maichat;

import android.app.Activity;
import android.app.AlertDialog;
import android.app.DatePickerDialog;
import android.app.TimePickerDialog;
import android.graphics.Color;
import android.text.InputType;
import android.util.Base64;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Spinner;
import android.widget.TextView;
import java.io.ByteArrayOutputStream;
import java.nio.ByteBuffer;
import java.nio.charset.CodingErrorAction;
import java.nio.charset.StandardCharsets;
import java.text.DateFormat;
import java.util.ArrayList;
import java.util.Calendar;
import java.util.Date;
import java.util.List;
import java.util.UUID;
import java.util.function.Consumer;
import org.json.JSONArray;
import org.json.JSONObject;

/** One bounded list/editor surface; callbacks can only update its original owner/context. */
final class AIAssistantTaskDialog {
    interface Gateway { void request(JSONObject request, Consumer<JSONObject> completion); }
    private static final long MAX_INTERVAL = 31622400;
    private static final int MAX_INSTRUCTION_BYTES = 16 * 1024;
    private final Activity activity;
    private final Gateway gateway;
    private final String session;
    private final AlertDialog dialog;
    private final LinearLayout body;
    private final TextView notice;
    private final List<JSONObject> tasks = new ArrayList<>();
    private final List<View> controls = new ArrayList<>();
    private int generation, nextOffset;
    private boolean closed, opened, busy, hasMore, listed;
    private EditText title, instruction, interval;
    private Spinner unit;
    private CheckBox repeating;
    private Button save, date, time;
    private long executeAt;
    private boolean fullInstruction, editable;
    private JSONObject editing, lastSave;
    private String lastSaveFields = "";
    private String loadedTitle = "", loadedInstruction = "";
    private long loadedExecuteAt, loadedInterval;

    AIAssistantTaskDialog(Activity activity, AIAssistantController controller, AIAssistantController.State clicked) {
        this(activity, ownerTitle(clicked), clicked.selected,
            (request, completion) -> controller.manageSessionTasks(clicked, request, completion));
    }
    // A fake gateway lets View tests own every receipt without initializing the Agent/account.
    AIAssistantTaskDialog(Activity activity, String ownerTitle, String session, Gateway gateway) {
        this.activity = activity;
        this.session = session;
        this.gateway = gateway;
        LinearLayout content = column();
        content.setPadding(dp(18), dp(6), dp(18), dp(12));
        content.setBackgroundColor(MaiChatTheme.PANEL);
        TextView owner = text("所属会话：" + ownerTitle, true);
        MaiChatTypography.apply(owner, MaiChatTypographyTokens.Role.METADATA);
        owner.setTextIsSelectable(true);
        content.addView(owner);
        TextView runtime = text("需设备运行、唤醒且在线 · 可能消耗额度", true);
        MaiChatTypography.apply(runtime, MaiChatTypographyTokens.Role.METADATA);
        content.addView(runtime);
        // Keep all execution limits available without pushing the task arrangement offscreen.
        // This disclosure only changes presentation; the owner and execution policy are fixed.
        TextView help = text("执行说明  ›", true);
        MaiChatTypography.apply(help, MaiChatTypographyTokens.Role.METADATA);
        help.setMinHeight(dp(44));
        help.setGravity(Gravity.CENTER_VERTICAL);
        help.setContentDescription("展开或收起定时任务执行说明");
        help.setFocusable(true);
        TextView limits = text("执行沿用该会话的模型与审批策略，可能消耗模型额度。所属设备的 MaiChat 须保持运行、唤醒和联网；手机挂起、强制退出或关闭 App 后不保证执行。\n最多显示 200 条任务；这里只显示最近结果。运行中的任务请在聊天中使用停止控制。\n间隔为 60 秒至 366 天。执行结束后跳过已错过的时点，不重叠或补跑积压。", true);
        limits.setVisibility(View.GONE);
        help.setOnClickListener(ignored -> {
            boolean expanded = limits.getVisibility() != View.VISIBLE;
            limits.setVisibility(expanded ? View.VISIBLE : View.GONE);
            help.setText(expanded ? "执行说明  ⌄" : "执行说明  ›");
        });
        content.addView(help); content.addView(limits);
        notice = text("", true);
        notice.setTextColor(MaiChatTheme.DANGER);
        notice.setVisibility(View.GONE);
        notice.addTextChangedListener(new android.text.TextWatcher() {
            @Override public void beforeTextChanged(CharSequence value, int start, int count, int after) { }
            @Override public void onTextChanged(CharSequence value, int start, int before, int count) {
                // Hidden empty notices must not reserve a blank paragraph above the editor.
                notice.setVisibility(value.length() == 0 ? View.GONE : View.VISIBLE);
            }
            @Override public void afterTextChanged(android.text.Editable value) { }
        });
        content.addView(notice);
        body = column();
        content.addView(body);
        ScrollView scroll = new ScrollView(activity);
        scroll.setFillViewport(false);
        scroll.addView(content);
        dialog = new AlertDialog.Builder(activity).setTitle("定时任务").setView(scroll)
            .setNegativeButton("关闭", null).create();
        dialog.setOnDismissListener(ignored -> { closed = true; generation++; });
    }
    private static String ownerTitle(AIAssistantController.State clicked) {
        String title = clicked.runtime(clicked.selected).optString("title");
        return title.isEmpty() ? clicked.selected : title;
    }
    void show() {
        if (opened || activity.isFinishing() || activity.isDestroyed()) return;
        opened = true;
        dialog.show();
        // Style the existing platform close action as a plain text control.
        Button close = dialog.getButton(AlertDialog.BUTTON_NEGATIVE);
        if (close != null) {
            close.setAllCaps(false); close.setTextColor(MaiChatTheme.TEXT);
            MaiChatTypography.apply(close, MaiChatTypographyTokens.Role.DETAIL);
        }
        if (dialog.getWindow() != null) {
            // AlertDialog initially sees a list without text inputs and adds this flag.
            // The same window later hosts an editor, which must be able to receive the IME.
            dialog.getWindow().clearFlags(WindowManager.LayoutParams.FLAG_ALT_FOCUSABLE_IM);
            dialog.getWindow().setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE
                | WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_HIDDEN);
        }
        renderList();
        loadList(false);
    }
    void dismiss() { closed = true; generation++; dialog.dismiss(); }
    AlertDialog window() { return dialog; }
    private boolean active(int expected) {
        return !closed && generation == expected && dialog.isShowing()
            && !activity.isFinishing() && !activity.isDestroyed();
    }
    private JSONObject request(String action) {
        return put(put(new JSONObject(), "action", action), "requestId", UUID.randomUUID().toString());
    }
    private static JSONObject put(JSONObject object, String key, Object value) {
        try { return object.put(key, value); }
        catch (org.json.JSONException invalid) { throw new IllegalArgumentException(invalid); }
    }
    private void call(JSONObject request, Consumer<JSONObject> completion) {
        final int context = generation;
        busy = true; enableControls(); notice.setText("处理中…");
        gateway.request(request, response -> {
            if (!active(context)) return;
            busy = false; enableControls();
            if (response == null || !session.equals(response.optString("session_id"))
                    || !request.optString("requestId").equals(response.optString("requestId"))) {
                notice.setText("任务回执与原会话不匹配，请刷新后重试。草稿已保留。"); return;
            }
            if (!response.optBoolean("ok")) {
                String error = response.optString("error", "任务操作失败");
                notice.setText(error + "\n草稿已保留，可重试相同操作。"); return;
            }
            notice.setText("");
            completion.accept(response);
        });
    }
    private void renderList() {
        generation++; body.removeAllViews(); controls.clear(); editing = null;
        dialog.setTitle("定时任务");
        LinearLayout actions = row();
        Button create = button("新建任务", ignored -> renderEditor(null));
        primary(create);
        actions.addView(create, weighted());
        actions.addView(button("刷新", ignored -> loadList(false)), weighted());
        body.addView(actions);
        if (tasks.isEmpty()) body.addView(text(listed ? "暂无任务。可新建一次性或固定间隔任务。" : "读取本会话的任务后显示安排与最近结果。", true));
        for (JSONObject task : tasks) {
            LinearLayout card = column();
            card.setPadding(0, dp(10), 0, dp(8));
            // A divider list keeps title, state and next due time ahead of secondary receipts.
            View divider = new View(activity); divider.setBackgroundColor(MaiChatTheme.BORDER);
            card.addView(divider, new LinearLayout.LayoutParams(-1, dp(1)));
            TextView taskTitle = text(task.optString("title", "未命名任务"), false);
            taskTitle.setTypeface(MaiChatTypography.semibold());
            card.addView(taskTitle);
            String fullSummary = summary(task);
            String[] lines = fullSummary.split("\n", 3);
            TextView details = text(lines[0] + (lines.length > 1 ? "\n" + lines[1] : ""), true);
            details.setTextIsSelectable(true);
            card.addView(details);
            LinearLayout actionsRow = row();
            actionsRow.addView(button("查看 / 编辑", ignored -> renderEditor(task)), weighted());
            if ("scheduled".equals(task.optString("status"))) {
                // Keep this object across failures: retrying cancellation preserves its request id.
                JSONObject cancelRequest = put(request("session_task_cancel"), "task_id", task.optString("task_id"));
                Button cancel = button("取消任务", ignored -> confirmCancel(task, cancelRequest));
                cancel.setTextColor(MaiChatTheme.DANGER);
                actionsRow.addView(cancel, weighted());
            }
            card.addView(actionsRow);
            LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(-1, -2);
            params.topMargin = dp(4); body.addView(card, params);
        }
        if (hasMore && tasks.size() < 200) body.addView(button("加载更多", ignored -> loadList(true)));
        enableControls();
    }
    private void loadList(boolean more) {
        if (busy) return;
        JSONObject request = put(put(request("session_task_list"), "offset", more ? nextOffset : 0), "limit", 10);
        call(request, response -> {
            JSONArray incoming = response.optJSONArray("tasks");
            if (incoming == null) { notice.setText("任务列表格式无效，请重试。"); return; }
            listed = true;
            if (!more) tasks.clear();
            for (int i = 0; i < incoming.length() && tasks.size() < 200; i++) {
                JSONObject task = incoming.optJSONObject(i);
                if (task == null || task.optString("task_id").isEmpty()) continue;
                int existing = -1;
                for (int j = 0; j < tasks.size(); j++)
                    if (tasks.get(j).optString("task_id").equals(task.optString("task_id"))) { existing = j; break; }
                if (existing < 0) tasks.add(task); else tasks.set(existing, task);
            }
            nextOffset = response.optInt("next_offset", 0);
            hasMore = response.optBoolean("has_more") && nextOffset > request.optInt("offset");
            renderList();
        });
    }
    private void confirmCancel(JSONObject task, JSONObject request) {
        if (busy) return;
        final int context = generation;
        new AlertDialog.Builder(activity).setTitle("取消任务？")
            .setMessage(task.optString("title") + "\n取消后不再执行后续安排；不会停止已经运行的聊天任务。")
            .setNegativeButton("保留", null).setPositiveButton("取消任务", (ignored, which) -> {
                if (active(context) && !busy)
                    call(request, response -> loadList(false));
            }).show();
    }
    private void renderEditor(JSONObject task) {
        generation++; body.removeAllViews(); controls.clear(); notice.setText("");
        editing = task; fullInstruction = task == null;
        dialog.setTitle(task == null ? "新建任务" : "编辑任务");
        editable = task == null || "scheduled".equals(task.optString("status"));
        lastSave = null; lastSaveFields = "";
        body.addView(button("返回列表", ignored -> { renderList(); notice.setText(""); }));
        if (task != null) {
            TextView status = text(summary(task), true);
            MaiChatTypography.apply(status, MaiChatTypographyTokens.Role.METADATA);
            status.setTextIsSelectable(true);
            body.addView(status);
        }
        title = edit("任务标题", "task_title", false); body.addView(title);
        instruction = edit("任务内容", "task_instruction", true); body.addView(instruction);
        executeAt = task == null ? (System.currentTimeMillis() / 60000 + 5) * 60000 : task.optLong("execute_at_utc_ms");
        body.addView(text("首次 / 下次执行时间（" + java.util.TimeZone.getDefault().getDisplayName() + "）", true));
        LinearLayout when = row();
        date = button("", ignored -> pickDate()); time = button("", ignored -> pickTime());
        when.addView(date, weighted()); when.addView(time, weighted()); body.addView(when); updateTimeLabels();
        repeating = new CheckBox(activity);
        repeating.setText("按固定间隔重复"); repeating.setTextColor(MaiChatTheme.TEXT);
        MaiChatTypography.apply(repeating, MaiChatTypographyTokens.Role.DETAIL);
        controls.add(repeating); body.addView(repeating);
        LinearLayout frequency = row();
        interval = edit("间隔数值", "task_interval", false); interval.setInputType(InputType.TYPE_CLASS_NUMBER);
        unit = new Spinner(activity);
        unit.setAdapter(new ArrayAdapter<>(activity, android.R.layout.simple_spinner_dropdown_item, new String[]{"秒", "分钟", "小时", "天"}));
        controls.add(unit); frequency.addView(interval, weighted()); frequency.addView(unit, weighted()); body.addView(frequency);
        repeating.setOnCheckedChangeListener((view, checked) -> enableControls());
        save = button("保存", ignored -> save()); primary(save); body.addView(save);
        if (task != null) {
            body.addView(button("重新读取原任务", ignored -> renderEditor(task)));
            title.setText(task.optString("title"));
            setInterval(task.optLong("repeat_interval_seconds"));
            if (!editable) notice.setText("此状态只可查看；运行中的任务请在聊天中停止。");
        } else setInterval(0);
        enableControls();
        if (task != null) loadInstruction(task, new ByteArrayOutputStream(), -1, -1);
    }
    private void loadInstruction(JSONObject task, ByteArrayOutputStream bytes, long revision, int total) {
        JSONObject request = put(put(put(request("session_task_get"), "task_id", task.optString("task_id")),
            "instruction_offset_bytes", bytes.size()), "instruction_limit_bytes", 4096);
        if (revision >= 0) put(request, "expected_revision", revision);
        call(request, response -> {
            try {
                JSONObject latest = response.getJSONObject("task");
                long actualRevision = latest.getLong("revision");
                int actualTotal = response.getInt("instruction_total_bytes");
                int next = response.getInt("next_offset_bytes");
                boolean complete = response.getBoolean("complete");
                byte[] chunk = Base64.decode(response.getString("instruction_base64"), Base64.DEFAULT);
                int received = bytes.size() + chunk.length;
                if (!task.optString("task_id").equals(latest.optString("task_id"))
                        || actualRevision <= 0 || (revision >= 0 && revision != actualRevision)
                        || actualTotal < 0 || actualTotal > MAX_INSTRUCTION_BYTES || (total >= 0 && total != actualTotal)
                        || chunk.length > 4096 || received > actualTotal
                        || (complete ? next != 0 : next != received))
                    throw new IllegalArgumentException("任务在读取期间改变，或内容不完整，请重新读取。");
                bytes.write(chunk, 0, chunk.length);
                if (complete) {
                    if (received != actualTotal) throw new IllegalArgumentException("任务内容不完整，请重新读取。");
                    String decoded = StandardCharsets.UTF_8.newDecoder().onMalformedInput(CodingErrorAction.REPORT)
                        .onUnmappableCharacter(CodingErrorAction.REPORT).decode(ByteBuffer.wrap(bytes.toByteArray())).toString();
                    editing = latest; editable = "scheduled".equals(latest.optString("status"));
                    title.setText(latest.optString("title")); instruction.setText(decoded);
                    executeAt = latest.optLong("execute_at_utc_ms"); updateTimeLabels();
                    setInterval(latest.optLong("repeat_interval_seconds")); fullInstruction = true;
                    // Compare the displayed complete body, including any platform newline
                    // normalization, so an untouched editor never rewrites the stored bytes.
                    loadedTitle = title.getText().toString();
                    loadedInstruction = instruction.getText().toString();
                    loadedExecuteAt = executeAt;
                    loadedInterval = latest.optLong("repeat_interval_seconds");
                    if (!editable) notice.setText("此状态只可查看；运行中的任务请在聊天中停止。");
                    enableControls();
                } else {
                    if (next >= actualTotal || chunk.length == 0) throw new IllegalArgumentException("任务内容分页无效，请重新读取。");
                    loadInstruction(task, bytes, actualRevision, actualTotal);
                }
            } catch (Exception invalid) {
                notice.setText(invalid instanceof IllegalArgumentException ? invalid.getMessage() : "任务内容无法完整读取，请重新读取。");
                fullInstruction = false; enableControls();
            }
        });
    }
    private void save() {
        if (busy || !fullInstruction || !editable) return;
        try {
            String displayedTitle = title.getText().toString();
            String taskTitle = displayedTitle.trim();
            String taskInstruction = instruction.getText().toString();
            boolean creating = editing == null;
            boolean titleChanged = creating || !displayedTitle.equals(loadedTitle);
            boolean instructionChanged = creating || !taskInstruction.equals(loadedInstruction);
            boolean timeChanged = creating || executeAt != loadedExecuteAt;
            if ((titleChanged && taskTitle.isEmpty()) || (instructionChanged && taskInstruction.trim().isEmpty()))
                throw new IllegalArgumentException("请填写任务标题和内容。");
            if (instructionChanged && taskInstruction.getBytes(StandardCharsets.UTF_8).length > MAX_INSTRUCTION_BYTES)
                throw new IllegalArgumentException("任务内容超过 16 KiB，请缩短后保存。");
            if (timeChanged && executeAt <= System.currentTimeMillis()) throw new IllegalArgumentException("请选择未来的执行时间。");
            long seconds = intervalSeconds(repeating.isChecked(), interval.getText().toString(), unit.getSelectedItemPosition());
            boolean intervalChanged = creating || seconds != loadedInterval;
            if (!titleChanged && !instructionChanged && !timeChanged && !intervalChanged) {
                renderList(); loadList(false); return;
            }
            JSONObject fields = new JSONObject();
            if (titleChanged) put(fields, "title", taskTitle);
            if (instructionChanged) put(fields, "instruction", taskInstruction);
            if (timeChanged) put(fields, "execute_at_utc_ms", executeAt);
            if (intervalChanged) put(fields, "repeat_interval_seconds", seconds);
            if (!creating) { put(fields, "task_id", editing.optString("task_id")); put(fields, "expected_revision", editing.optLong("revision")); }
            String fingerprint = fields.toString();
            // Persist the exact request across identical retries. Any edited field gets a new id.
            if (lastSave == null || !fingerprint.equals(lastSaveFields)) {
                lastSave = fields; put(lastSave, "action", creating ? "session_task_create" : "session_task_update");
                put(lastSave, "requestId", UUID.randomUUID().toString()); lastSaveFields = fingerprint;
            }
            call(lastSave, response -> { renderList(); loadList(false); });
        } catch (IllegalArgumentException invalid) { notice.setText(invalid.getMessage()); }
    }
    static long intervalSeconds(boolean repeat, String value, int unit) {
        if (!repeat) return 0;
        long[] multiplier = {1, 60, 3600, 86400};
        try {
            if (unit < 0 || unit >= multiplier.length || !value.trim().matches("[0-9]+")) throw new NumberFormatException();
            long amount = Long.parseLong(value.trim());
            if (amount > MAX_INTERVAL / multiplier[unit]) throw new NumberFormatException();
            long seconds = amount * multiplier[unit];
            if (seconds < 60) throw new NumberFormatException();
            return seconds;
        } catch (NumberFormatException invalid) { throw new IllegalArgumentException("重复间隔须为 60 秒至 366 天的整数。"); }
    }
    private void setInterval(long seconds) {
        repeating.setChecked(seconds > 0);
        long[] factors = {1, 60, 3600, 86400}; int chosen = 1;
        if (seconds > 0) { chosen = 0; for (int i = 1; i < factors.length; i++) if (seconds % factors[i] == 0) chosen = i; }
        unit.setSelection(chosen); interval.setText(seconds > 0 ? Long.toString(seconds / factors[chosen]) : "1");
    }
    private void pickDate() {
        final int context = generation;
        Calendar selected = Calendar.getInstance(); selected.setTimeInMillis(executeAt);
        DatePickerDialog picker = new DatePickerDialog(activity, (view, year, month, day) -> {
            if (!active(context)) return;
            selected.set(Calendar.YEAR, year); selected.set(Calendar.MONTH, month); selected.set(Calendar.DAY_OF_MONTH, day);
            executeAt = selected.getTimeInMillis(); updateTimeLabels();
        }, selected.get(Calendar.YEAR), selected.get(Calendar.MONTH), selected.get(Calendar.DAY_OF_MONTH));
        picker.show();
    }
    private void pickTime() {
        final int context = generation;
        Calendar selected = Calendar.getInstance(); selected.setTimeInMillis(executeAt);
        new TimePickerDialog(activity, (view, hour, minute) -> {
            if (!active(context)) return;
            selected.set(Calendar.HOUR_OF_DAY, hour); selected.set(Calendar.MINUTE, minute);
            selected.set(Calendar.SECOND, 0); selected.set(Calendar.MILLISECOND, 0);
            executeAt = selected.getTimeInMillis(); updateTimeLabels();
        }, selected.get(Calendar.HOUR_OF_DAY), selected.get(Calendar.MINUTE), android.text.format.DateFormat.is24HourFormat(activity)).show();
    }
    private void updateTimeLabels() {
        date.setText(DateFormat.getDateInstance(DateFormat.MEDIUM).format(new Date(executeAt)));
        time.setText(DateFormat.getTimeInstance(DateFormat.SHORT).format(new Date(executeAt)));
    }
    private void enableControls() {
        for (View control : controls) control.setEnabled(!busy);
        if (editing != null || save != null && body.indexOfChild(save) >= 0) {
            boolean canEdit = !busy && editable && fullInstruction;
            if (title != null) title.setEnabled(canEdit);
            if (instruction != null) instruction.setEnabled(canEdit);
            if (date != null) date.setEnabled(canEdit);
            if (time != null) time.setEnabled(canEdit);
            if (repeating != null) repeating.setEnabled(canEdit);
            if (unit != null) unit.setEnabled(canEdit && repeating.isChecked());
            if (interval != null) interval.setEnabled(canEdit && repeating.isChecked());
            if (save != null) save.setEnabled(canEdit);
        }
        for (View control : controls) control.setAlpha(control.isEnabled() ? 1f : .45f);
    }
    private String summary(JSONObject task) {
        String status = task.optString("status");
        String state;
        switch (status) {
            case "scheduled": state = "待执行"; break;
            case "running": case "started": state = "运行中"; break;
            case "completed": case "succeeded": state = "已完成"; break;
            case "failed": state = "失败"; break;
            case "canceled": case "cancelled": state = "已取消"; break;
            case "missed": state = "已错过"; break;
            case "uncertain": state = "执行情况待确认"; break;
            default: state = status.isEmpty() ? "未知" : status;
        }
        long seconds = task.optLong("repeat_interval_seconds");
        String frequency = "仅一次";
        if (seconds > 0) {
            if (seconds % 86400 == 0) frequency = "每 " + seconds / 86400 + " 天";
            else if (seconds % 3600 == 0) frequency = "每 " + seconds / 3600 + " 小时";
            else if (seconds % 60 == 0) frequency = "每 " + seconds / 60 + " 分钟";
            else frequency = "每 " + seconds + " 秒";
        }
        long next = task.optLong("execute_at_utc_ms");
        String result = "状态：" + state + " · " + frequency
            + "\n" + ("scheduled".equals(status) ? "下次执行：" : "安排时间：") + formatTime(next);
        long finished = task.optLong("last_finished_at_utc_ms");
        String outcome = task.optString("last_outcome");
        if (finished > 0 || !outcome.isEmpty()) result += "\n最近结果：" + outcomeText(outcome) + (finished > 0 ? " · " + formatTime(finished) : "");
        if (!task.optString("error").isEmpty()) result += "\n错误：" + task.optString("error")
            + (task.optBoolean("error_truncated") ? "（错误内容已截短）" : "");
        if (!task.optString("message_id").isEmpty()) result += "\n关联消息：" + task.optString("message_id");
        return result;
    }
    private static String outcomeText(String outcome) {
        switch (outcome) {
            case "completed": case "success": case "succeeded": return "成功";
            case "failed": case "failure": return "失败";
            case "missed": return "已错过";
            case "canceled": case "cancelled": return "已取消";
            default: return outcome.isEmpty() ? "暂无" : outcome;
        }
    }
    private static String formatTime(long value) {
        return value > 0 ? DateFormat.getDateTimeInstance(DateFormat.MEDIUM, DateFormat.SHORT).format(new Date(value)) : "暂无";
    }
    private LinearLayout column() { LinearLayout view = new LinearLayout(activity); view.setOrientation(LinearLayout.VERTICAL); return view; }
    private LinearLayout row() { LinearLayout view = new LinearLayout(activity); view.setOrientation(LinearLayout.HORIZONTAL); return view; }
    private LinearLayout.LayoutParams weighted() { return new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1); }
    private TextView text(String value, boolean detail) {
        TextView view = new TextView(activity); view.setText(value);
        MaiChatTypography.apply(view, detail ? MaiChatTypographyTokens.Role.DETAIL : MaiChatTypographyTokens.Role.BODY);
        view.setTextColor(detail ? MaiChatTheme.SECONDARY : MaiChatTheme.TEXT);
        view.setPadding(0, dp(5), 0, dp(5)); return view;
    }
    private Button button(String value, View.OnClickListener listener) {
        Button view = new Button(activity); view.setText(value); view.setAllCaps(false);
        MaiChatTypography.apply(view, MaiChatTypographyTokens.Role.DETAIL);
        // Text actions stay plain; only create/save receive the small primary surface.
        view.setTextColor(MaiChatTheme.TEXT); view.setMinHeight(dp(44));
        view.setMinimumHeight(dp(44)); view.setPadding(dp(10), dp(6), dp(10), dp(6));
        view.setBackgroundColor(Color.TRANSPARENT); view.setStateListAnimator(null);
        view.setOnClickListener(listener); controls.add(view); return view;
    }
    private void primary(Button view) {
        view.setTextColor(Color.WHITE);
        view.setBackground(MaiChatTheme.bordered(0xff262626, MaiChatTheme.CONTROL_BORDER, 8, activity));
        view.setTypeface(MaiChatTypography.semibold());
    }
    private EditText edit(String hint, String tag, boolean multiline) {
        EditText view = new EditText(activity); view.setHint(hint); view.setTag(tag);
        view.setTextColor(MaiChatTheme.TEXT); view.setHintTextColor(MaiChatTheme.SECONDARY);
        MaiChatTypography.apply(view, MaiChatTypographyTokens.Role.BODY);
        view.setInputType(InputType.TYPE_CLASS_TEXT | (multiline ? InputType.TYPE_TEXT_FLAG_MULTI_LINE : InputType.TYPE_TEXT_FLAG_CAP_SENTENCES));
        // Keep a stable editor height while original UTF-8 pages arrive; scroll long bodies.
        view.setMinLines(multiline ? 4 : 1); if (multiline) view.setMaxLines(4);
        view.setGravity(Gravity.TOP | Gravity.START);
        view.setPadding(dp(10), dp(9), dp(10), dp(9));
        view.setBackground(MaiChatTheme.bordered(MaiChatTheme.GROUPED_PAGE, MaiChatTheme.BORDER, 8, activity));
        LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(-1, -2); params.topMargin = dp(8); view.setLayoutParams(params);
        controls.add(view); return view;
    }
    private int dp(float value) { return MaiChatTheme.dp(activity, value); }
}
